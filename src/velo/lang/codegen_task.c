/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Per-task native function emission: the private-task reachability scan,
 * the C signature (lower_native_signature), one native C function per task
 * (emit_native_task), and the `main` entry task's run_fn with its argv fill
 * and its error rendering (emit_native_main_task). Split out of
 * codegen_stmt.c; see that file's header for the family. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h"    /* VELO_LANG_LL_DEST_MAX */
#include "velo/lang/exit_plan.h" /* the CALL scope verdict */
#include "velo/lang/gen_trace.h" /* --trace-gen */
#include "velo/lang/meta.h"
#include "velo/lang/type.h"

/* True if some node in @p n's subtree is a bare IDENT named @p name — a call
 * callee, a task-as-value, or (a harmless over-count) a local of the same name.
 * A dotted `X.name` ATTR is not a bare IDENT, but a private name is never
 * reachable dotted, so a flat-IDENT scan is exactly right for it. */
typedef struct {
    const char *name;
    uint32_t len;
} node_refs_ident_q_t;

static velo_ast_visit_t
node_refs_ident_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *name = ((node_refs_ident_q_t *)ctx)->name;
    uint32_t len = ((node_refs_ident_q_t *)ctx)->len;
    if (n->kind == VELO_AST_IDENT && n->text_len == len &&
        memcmp(n->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_refs_ident(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    node_refs_ident_q_t q = {name, len};
    return velo_ast_visit(n, node_refs_ident_visit, &q);
}

/* Whether a PRIVATE task is referenced by any task in its OWN module (the only
 * module that can reach it). Used to decide `static`: a referenced private task
 * is used within the TU (so `static` is safe), a dead one stays external so the
 * `static`+unused pair never trips a host's -Wunused-function. Own-module scan
 * includes @p task itself (a self-recursive private task references itself).
 *
 * Conservative in one safe direction: it scans task/method BODIES (`d->b`), not
 * a decl's `items` (a default-param value expr). A private task referenced ONLY
 * from a default value is left external — codegen still expands and uses it, so
 * the C is external-and-used (compiles fine); it merely forgoes the `static`
 * nicety. Never the other way (a used task marked static-but-unreferenced).
 *
 * This predicate is deliberately NOT routed through decl_has_feature: that
 * walker exists to close latches whose UNDER-detection emits WRONG C (an
 * undeclared pool, an unreferenced helper); this predicate's under-detection is
 * the opposite risk direction (a needlessly-external symbol, never a compile
 * error), and routing it through decl_has_feature would be a real BEHAVIOUR
 * change here (unlike the latches above, a default CAN genuinely call another
 * private task, `x: int = helper()`). */
static bool
private_task_referenced(const cg_t *cg, const velo_ast_node_t *task)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->mod_id == task->mod_id &&
            node_refs_ident(d->b, task->text, task->text_len)) {
            return true;
        }
        /* A struct OR enum method (a TASK_DECL in the owner's
         * method container) in the same module can also call the private
         * task. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->mod_id == task->mod_id && d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (node_refs_ident(d->b->items.items[m]->b, task->text,
                                    task->text_len)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* `<ret> velo_user_<name>(<p0type> p0, …)` over native C types. When the
 * program has structs, a `velo_arena_t *velo__arena` is threaded as the first
 * parameter (structs are arena-allocated). Struct params/returns are
 * by-pointer.
 *
 * @p decl_only says which of the two shapes this SHARED site is building:
 * a DEFINITION's return type goes on its own line, matching
 * every other function definition this emitter writes (and this project's
 * own hand-written C style — AlwaysBreakAfterReturnType: AllDefinitions);
 * a bare forward DECLARATION (`;`-terminated, no body ever follows it) stays
 * on ONE line — there is no brace-placement reason to split it, and a split
 * decl is what clang-format would silently re-collapse (its
 * AllDefinitions rule does not reach a body-less declaration), which is
 * exactly the shape a raw, unformatted build exposes
 * (test_codegen_private_task_linkage: `static int64_t \nvelo_user__live`
 * instead of one line). */
cx_node_t *
lower_native_signature(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                       const velo_ast_node_t *owner, bool decl_only)
{
    cx_node_t *seq = cx_seq(cg);
    /* A PRIVATE (`_name`) top-level task gets internal linkage, keeping its
     * symbol out of the generated program's exports (so it cannot clash with a
     * host's C, and the compiler may inline it). Module mangling already
     * namespaces it, so this is a linkage nicety, not what makes it private.
     * Not a method (owner != NULL — a method's name rides its struct's)
     * and not `main` (the host driver constructs it). Lowered here, the one
     * signature site the definition and the forward-decl pass share.
     *
     * Only when REFERENCED: the sync path emits every task (a dead one is
     * harmless external code the linker drops), but a dead `static` function
     * trips -Wall's -Wunused-function — which the embedding host this `static`
     * serves compiles with. A private task is callable only within its own
     * module, so private_task_referenced asks exactly that: referenced → static
     * (used in the TU, never unused); dead → external, unflagged. */
    /* The BASE name (velo_ast_decl_base_name): a clone of an imported
     * private generic is named `mod___M____merge___G___int`, so
     * its own text does not start with the `_` that makes it private. */
    uint32_t base_len = 0;
    const char *base = velo_ast_decl_base_name(task, &base_len);
    /* The body of a task with a per-call long-lived region: a static
     * function its wrapper alone calls (emit_ll_call_wrapper). */
    const bool ll_body =
        !decl_only && cg->ll_per_call && cg->cur_native_task == task;
    /* The `velo_lld_` entry of a task with destination parameters: a call
     * that names their regions goes through it (emit_ll_call_wrapper). */
    const bool lld = cg->sig_lld;
    const uint16_t dests = ll_body || lld ? cg_task_ll_dests(cg, task) : 0;
    const char *prefix = ll_body       ? "velo_llb_"
                         : lld         ? "velo_lld_"
                         : cg->sig_par ? "velo_par_"
                                       : cg->user_prefix;
    if (ll_body || (owner == NULL && !is_main_task(task) &&
                    velo_ast_name_is_private(base, base_len) &&
                    private_task_referenced(cg, task))) {
        cx_push(cg, seq, cx_text(cg, "static "));
    }
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod,
                         task_ret_struct(cg, task), NULL, task_ret_type(task),
                         (int)task_ret_ctype(cg, task), NULL));
    /* cx_emit_native_type's own text already ends in a separating space (see
     * every other call site that follows it directly with a name, e.g. a
     * struct field) — so a single-line prototype needs NOTHING here, only a
     * multi-line definition adds the newline that puts the name on its own
     * line. */
    if (!decl_only) {
        cx_push(cg, seq, cx_text(cg, "\n"));
    }
    /* A method is velo_user_<Struct>___S___<name>; its receiver is passed as
     * `self` (its first param, typed as the struct by the checker). The STRUCT
     * is what carries the namespace here — a method's own name is only ever a
     * suffix of its owner's, so it is written verbatim. */
    if (owner != NULL) {
        cx_push(cg, seq,
                cx_member_cname(cg, prefix, mod, owner, task->text,
                                task->text_len));
    } else {
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, mod, task, prefix, NULL,
                             0, NULL));
    }
    /* No instantiation suffix: a generic specialization arrives as a
     * concrete CLONE whose name already carries the suffix (minted by the
     * front end at clone time). */
    cx_push(cg, seq, cx_text(cg, "("));
    bool first = true;
    /* NOTE: DUNDERS take this full pool-threaded signature like every other
     * native fn — the checker rewrites the whole dunder protocol into
     * ordinary method calls (build_dunder_call), so every dunder reaches
     * the GENERIC call-arg threading. A "fixed (arena, err) dunder
     * signature" exemption was tried and reverted (review: it broke
     * operator dunders, explicit __hash__ calls, and @derive[eq] over
     * dunder-bearing fields — all generic callers). The struct-set/dict
     * helper families' forward decls and calls must match THIS chain; they
     * share lower_pool_prefix below. */
    if (native_uses_arena(cg)) {
        cx_push(cg, seq, cx_text(cg, "velo_arena_t *velo__arena"));
        first = false;
    }
    if (!lld && (ll_body || cg_task_has_ll(cg, task))) {
        /* a region root's long-lived arena (only its run wrapper calls it),
         * or a per-call region (only its wrapper calls the body) */
        cx_push(cg, seq, cx_text(cg, ", velo_arena_t *velo__ll"));
    }
    for (int i = 0; i < VELO_LANG_LL_DEST_MAX; i++) {
        if (((dests >> i) & 1u) != 0) {
            cx_push(cg, seq,
                    cx_textf(cg, ", velo_arena_t *%s", cg_ll_arena_name(i)));
        }
    }
    if (cg->native_has_files) {
        if (!first) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, cx_text(cg, "velo_lang_file_pool_t *velo__files"));
        first = false;
    }
    if (cg->native_has_channels) {
        if (!first) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, cx_text(cg, "velo_chan_pool_t *velo__chans"));
        first = false;
    }
    if (cg->native_has_sockets) {
        if (!first) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, cx_text(cg, "velo_lang_socket_pool_t *velo__sockets"));
        first = false;
    }
    if (cg->native_has_fallible) {
        if (!first) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, cx_text(cg, "velo_error_code_t *velo__err"));
        first = false;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (!first) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        first = false;
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, param_struct(cg, p),
                             NULL, p->rtype, (int)param_ctype(cg, p), NULL));
        cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
    }
    if (first) {
        cx_push(cg, seq, cx_text(cg, "void"));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* True when a body's LAST statement always leaves the function (so the
 * fall-off-end defer emission would be dead code, which -Wall and tidy
 * flag). Conservative: an if/match tail counts as fall-through even when
 * every arm returns. */
static bool
body_ends_terminal(const velo_ast_node_t *body)
{
    if (body->items.count == 0) {
        return false;
    }
    velo_ast_kind_t k = body->items.items[body->items.count - 1]->kind;
    return k == VELO_AST_RETURN || k == VELO_AST_FAIL;
}

/* The function of @p task's own name when its long-lived region is made per
 * call (cg_task_ll_per_call): it borrows the region from the caller's arena,
 * calls the static `velo_llb_` body, and adopts the region back into that
 * arena, so every way the body returns (a return, the fall-off end, `fail`,
 * a propagated error, a latched fault's bail) gives it back at the same
 * place (escape.h VELO_LANG_LL_CALL). With destination parameters (MM v4
 * slice C) that is the `velo_lld_` entry (@p lld), which hands the body each
 * region its caller names (the call's own where it names none), and the
 * task's own name forwards to it naming none. A task whose call needs no
 * region of its own (cg_task_ll_borrows) borrows none: the body keeps into
 * `velo__arena`. */
static void
emit_ll_call_wrapper(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                     const velo_ast_node_t *owner, bool lld)
{
    uint16_t dests = cg_task_ll_dests(cg, task);
    const bool fwd = !lld && dests != 0;
    const bool borrow = !fwd && cg_task_ll_borrows(cg, task);
    const char *region = borrow ? "&velo__llr" : "velo__arena";
    cx_node_t *fn = cx_seq(cg);
    cg->sig_lld = lld;
    cx_push(cg, fn, lower_native_signature(cg, mod, task, owner, false));
    cg->sig_lld = false;
    cx_push(cg, fn, cx_text(cg, "\n{\n    "));
    if (borrow) {
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_t velo__llr;\n"
                            "    velo_arena_borrow_spare(&velo__llr, "
                            "velo__arena);\n    "));
    }
    const bool valued = task_ret_ctype(cg, task) != CT_VOID;
    if (valued) {
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod,
                             task_ret_struct(cg, task), NULL,
                             task_ret_type(task), (int)task_ret_ctype(cg, task),
                             NULL));
        cx_push(cg, fn, cx_text(cg, "velo__llret = "));
    }
    const char *callee_pfx = fwd ? "velo_lld_" : "velo_llb_";
    /* a method's receiver is its first parameter, forwarded below */
    cx_push(cg, fn,
            owner != NULL ? cx_member_cname(cg, callee_pfx, mod, owner,
                                            task->text, task->text_len)
                          : cx_delegate2(cg, cx_emit_user_name_pfx, mod, task,
                                         callee_pfx, NULL, 0, NULL));
    /* The arguments in lower_native_signature's order (arena, velo__ll,
     * the destinations, files, chans, sockets, err, the parameters; the
     * entry's without velo__ll): keep the two in step. */
    cx_push(cg, fn,
            fwd ? cx_text(cg, "(velo__arena")
                : cx_textf(cg, "(velo__arena, %s", region));
    for (int i = 0; i < VELO_LANG_LL_DEST_MAX; i++) {
        if (((dests >> i) & 1u) == 0) {
            continue;
        }
        const char *d = cg_ll_arena_name(i);
        cx_push(cg, fn,
                fwd ? cx_text(cg, ", NULL")
                    : cx_textf(cg, ", %s != NULL ? %s : %s", d, d, region));
    }
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_text(cg, ", velo__files"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, fn, cx_text(cg, ", velo__chans"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_text(cg, ", velo__sockets"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_text(cg, ", velo__err"));
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, cx_ident(cg, p->text, p->text_len));
    }
    cx_push(cg, fn, cx_text(cg, ");\n"));
    if (borrow) {
        cx_push(
            cg, fn,
            cx_text(cg, "    velo_arena_adopt(velo__arena, &velo__llr);\n"));
    }
    if (valued) {
        cx_push(cg, fn, cx_text(cg, "    return velo__llret;\n"));
    }
    cx_push(cg, fn, cx_text(cg, "}\n\n"));
    cx_write(cg, fn);
}

/* Emit one native C function for @p task under the currently-active generic
 * substitution (g_tsubst) — the whole function for a non-generic task, or a
 * single specialization for a generic one (emit_native_task loops over the
 * distinct instantiations). The function is built as ONE cx tree and written
 * before the substitution window and the hoisted-name set go away. */
static void
emit_native_task_one(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                     const velo_ast_node_t *owner)
{
    cg->cur_native_task = task;
    cg->n_eu_defers = 0;
    cg->in_eu_defer_body = 0;
    cg->eu_defer_entry_loop_depth = 0;
    cg->sync_loop_chain = NULL; /* no enclosing loop yet either */
    cg->n_domain_marks = 0;     /* not inside a Domain body */
    /* A per-call long-lived region: this function is the static body its
     * wrapper calls (emit_ll_call_wrapper, below). */
    cg->ll_per_call = !task->is_generator && cg_task_ll_per_call(cg, task);
    cx_node_t *fn = cx_seq(cg);
    cx_push(cg, fn, lower_native_signature(cg, mod, task, owner, false));
    cx_push(cg, fn, cx_text(cg, "\n{\n"));
    cg->indent = 1;

    /* The arena is threaded to every native function so calls can pass it on;
     * a leaf task that constructs nothing never reads it. */
    if (native_uses_arena(cg)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__arena;\n"));
    }
    /* a destination parameter only forwarded to a callee that keeps
     * nothing through it is never read, nor is the call's own region when
     * every store keeps into a destination */
    uint16_t dests = cg->ll_per_call ? cg_task_ll_dests(cg, task) : 0;
    if (dests != 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__ll;\n"));
    }
    for (int i = 0; i < VELO_LANG_LL_DEST_MAX; i++) {
        if (((dests >> i) & 1u) != 0) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "(void)%s;\n", cg_ll_arena_name(i)));
        }
    }
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__files;\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__sockets;\n"));
    }
    /* a parameter the body only REBINDS (`xs = [9]`, a for-loop
     * var or a match capture of the same name; never read after) is "set but
     * not used" to the C compiler. The rebind is local — the VM agrees: a
     * container parameter is shared by reference, a rebinding only repoints the
     * callee's own name — so keep the store and mark the parameter used, like
     * the pool aliases above. */
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *par = task->items.items[i];
        if (velo_ast_subtree_writes_name(task->b, par->text, par->text_len)) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "(void)"));
            cx_push(cg, fn, cx_ident(cg, par->text, par->text_len));
            cx_push(cg, fn, cx_text(cg, ";\n"));
        }
    }

    /* Entry guard: a call reached after a latched error returns at once (so a
     * recursive/looping caller can't spin), mirroring the boxed entry guard.
     * Also keeps velo__err used even in a fault-free leaf. */
    if (cg->native_has_fallible) {
        if (cg_dunder_needs_entry_guard(cg, task)) {
            /* entered by the runtime with no call in the source: the
             * recursion guard is here, and the latch below returns */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo_cg_call_depth(velo__err);\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, lower_native_error_bail(cg, mod));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        /* A STRUCT method called on a None receiver faults HERE, before the
         * body; see cx_method_none_guard. */
        if (owner != NULL && owner->kind == VELO_AST_STRUCT_DECL) {
            cx_node_t *g = cx_method_none_guard(
                cg, task, lower_native_error_bail(cg, mod));
            if (g != NULL) {
                cx_push(cg, fn, g);
            }
        }
    }

    /* Params are C parameters; every other local is a function-scoped C
     * value per ALLOCATION (a name re-bound at an incompatible type gets a
     * second variable — the name-allocation engine), hoisted so a
     * branch-bound local stays visible after (the checker's flat scope). The
     * BODY builds FIRST — minting allocations as its bindings lower — and
     * the declarations build after, from the allocation list; the tree's
     * push-order/build-order split is what makes that possible. */
    local_set_t locals = {0};
    for (size_t i = 0; i < task->items.count; i++) {
        local_add(&locals, task->items.items[i]->text,
                  task->items.items[i]->text_len);
    }
    size_t nparams = locals.count;
    collect_locals(cg, mod, task->b, &locals);
    cg->locals = &locals;
    cg_alloc_reset(cg);
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *par = task->items.items[i];
        cg_alloc_seed_param(cg, par->text, par->text_len, param_ctype(cg, par),
                            param_struct(cg, par), par->rtype);
    }
    /* TRUE for the entire span that
     * lowers this generator's OWN statements (this loop, right below) —
     * the point from which lower_native_error_bail / the FAIL and RETURN
     * arms must redirect every exit through velo__gen_leave rather than
     * returning directly. Set here, BEFORE the loop that actually calls
     * lower_native_stmt for each statement, because that is when those
     * emitters run — NOT at the later point where this already-built
     * `body` tree is merely appended into `fn`'s text; setting it there
     * would be silently inert. False again before the accumulator/enter()
     * code below (that code is not reached through lower_native_stmt, so
     * it is unaffected either way, but false is also correct there: the
     * enter() check's own failure bail must NOT redirect — nothing was
     * entered yet). */
    /* --trace-gen funnels every exit through the same
     * label too: that is where the collect's outcome and `free` are written.
     * Every generator's eager form holds a depth level, so the
     * label is unconditional for a generator. */
    cg->in_gen_eager = task->is_generator;
    cx_node_t *body = cx_seq(cg);
    const bool shared_derived = task_is_shared_derived(cg, task, owner);
    /* THE CALL SCOPE: the exit plan's verdict, lowered by every return arm
     * (lower_call_rewind) and the fall-off end below. */
    cg->call_rewinds = false;
    cg->call_carries = false;
    if (!task->is_generator && !shared_derived && !cg->in_native_main_task &&
        cg->prog != NULL && task->rtype != NULL && native_uses_arena(cg)) {
        const struct velo_lang_exit_plan *xp = cg_plan_of(cg, task);
        cg->call_rewinds = xp != NULL && xp->call_rewinds;
        cg->call_carries = cg->call_rewinds && xp->call_carries;
    }
    if (shared_derived) {
        /* A @derive'd `__eq__`/`__hash__`/`__str__` is a SHELL over the
         * shared routine (velo/lang/cgstruct.h), not a
         * lowering of its synthesized body -- the body stays in the tree for
         * the checker and the feature scans (it is what makes the program
         * fallible and the method's return site a fault site). */
        cx_push(cg, body, lower_shared_derived_body(cg, mod, task, owner));
    }
    for (size_t i = 0;
         !shared_derived && i < task->b->items.count && !cg->failed; i++) {
        cx_push(cg, body, lower_native_stmt(cg, mod, task->b->items.items[i]));
    }
    cg->in_gen_eager = false;
    if (cg->n_eu_defers > 0 && !body_ends_terminal(task->b)) {
        /* Fall-off-end defers: the implicit normal exit runs them too (the
         * VM's compiler emits the same at its HALT edge). Skipped after a
         * terminal statement — dead code there. */
        cx_push(cg, body, lower_eu_defer_bodies(cg, mod, false));
    }
    if (!body_ends_terminal(task->b) && !task->is_generator) {
        /* THREE DISTINCT REASONS THIS POSITION CAN BE REACHED, and the
         * bail covers all three without caring which:
         *
         * FALLIBLE: the statement guard can skip a NESTED return (one inside
         * a guarded if/match), so a fault would fall off the end of a valued
         * C function — C11 6.9.1p12 UB.
         *
         * DEFINITE-RETURN (typecheck.c check_definite_return, incl. the L4
         * enum-totality rule): the CHECKER can prove a body always returns
         * through a construct the C COMPILER cannot — an enum-total `match`
         * lowers to a chain of real `if (subj == MEMBER)` runtime tests with
         * no syntactic `else`, so gcc/clang's own "control reaches end of
         * non-void function" fires even though every member is covered.
         * (A wildcard/capture arm is the one shape where the two happen to
         * agree: it lowers to `if (1) { … }`, which the compiler can itself
         * prove exhaustive, so this bail is dead-but-harmless there.) For
         * these two the position is unreachable at run time.
         *
         * NONE ! E: check_definite_return exempts it, so this IS that body's
         * ok exit at run time; the zeroed record has its error flag clear
         * (the eu defers above ran with `false`, so no errdefer). Never
         * replace this bail with a trap.
         *
         * This terminal bail is the reachable-to-the-compiler path's return;
         * a body ending in a top-level return never gets here (dead code
         * that -Wall and tidy would flag). A GENERATOR is exempt: its
         * collect machinery emits its own unconditional
         * `return velo__gen_acc;` after the body — the bail preempted it
         * and every collect returned NULL. */
        cx_push(cg, body, lower_call_rewind(cg, NULL));
        cx_push(cg, body, cx_indent(cg));
        cx_push(cg, body, lower_native_error_bail(cg, mod));
    }
    /* Declarations: per name (params first, then collect_locals order —
     * byte-stable), each of its NON-PARAM allocations in mint order (a
     * re-bound parameter's ordinal-2 allocation needs a declaration even
     * though the param itself is declared by the signature) — or the legacy
     * single decl for a body name no binding statement allocated (a match
     * capture). */
    for (size_t i = 0; i < locals.count; i++) {
        uint32_t nlen = (uint32_t)strlen(locals.names[i]);
        bool any = false;
        for (cg_alloc_t *a = cg->alloc_head; a != NULL; a = a->next) {
            if (a->len != nlen || memcmp(a->name, locals.names[i], nlen) != 0 ||
                a->is_param) {
                continue;
            }
            any = true;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_delegate2(cg, cx_emit_native_type, mod, a->sdecl, NULL,
                                 a->ltype, a->ct, NULL));
            cx_push(cg, fn, cg_alloc_spelling(cg, a, a->name, a->len));
            cx_push(cg, fn,
                    cx_textf(cg, " = %s;\n", ct_zero((cg_ctype_t)a->ct)));
        }
        if (any || i < nparams) {
            continue; /* a param with no re-binding declares nothing here */
        }
        const velo_ast_node_t *sdecl = NULL;
        const struct velo_lang_type *ltype = NULL;
        cg_ctype_t lt = native_local_type(cg, mod, task, locals.names[i], nlen,
                                          &sdecl, &ltype);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, sdecl, NULL, ltype,
                             (int)lt, NULL));
        /* An IDENT node (a C-keyword name gets its `_` suffix), arena-copied
         * so the node never borrows the freed local_set_t. */
        cx_push(cg, fn, cx_copy_n(cg, CX_IDENT, locals.names[i], nlen));
        cx_push(cg, fn, cx_textf(cg, " = %s;\n", ct_zero(lt)));
    }
    if (task->is_generator && !cg->failed) {
        /* The generator frame (slice-1 scaffold): the hidden collector every
         * `yield` appends into, declared after the hoisted locals; falling
         * off the end returns it (exhaustion). The velo__ prefix is
         * lexer-unforgeable, so no user local collides. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_list_i64 *velo__gen_acc = "
                            "velo_cglist_i64_new(velo__arena, "
                            "(const int64_t *)0, 0);\n"));
        /* THE OUTERMOST PULL'S OWN DEPTH: binding a generator
         * eagerly (`xs: List[T] = gen(...)`) bypasses the step machinery
         * entirely for THIS generator's own body — its first yield lowers
         * as a plain inline append a few lines below, never a `_step`
         * call — so unlike the lazy for-in site (lower_native_for), there
         * is no per-element call here to hang an enter/leave pair on. What
         * the VM counts as "the outermost gen_pull, entered once per
         * element and reset between them" is instead held here as ONE
         * persistent level for the WHOLE eager collection: since every
         * nested delegation call this generator's body makes (through the
         * depth-checked lower_native_for / emit_gen_branch call sites)
         * adds to whatever baseline is already held, a single +1 held for
         * the entire function reaches the identical maximum depth as the
         * VM's per-element +1 does for its deepest element — proved by
         * hand for a 3-level chain (native and VM both bottom out at
         * depth 4) and pinned at the exact boundary below.
         *
         * REVIEW ROUND 2 BLOCKER: round 1's matching leave() sat at only
         * TWO of this function's exits (the bare early return, the
         * fall-through return below) — every OTHER exit a fallible
         * generator body can take (an automatic per-statement guard bail,
         * an explicit `fail`) skipped it, leaking the level onto this
         * THREAD-local, never-reset counter forever and spuriously
         * depth-faulting a LATER, wholly unrelated generator pull on the
         * same OS thread — not something that "never survives past this
         * task's own teardown", since the counter belongs to the THREAD,
         * not the task. So now every exit funnels through ONE
         * `goto velo__gen_leave;` — velo__gen_ret carries the value/error
         * to return, mirroring how in_native_main_task funnels every exit
         * through `goto velo__terminate`. A single exit label cannot grow
         * a second, unguarded one the way scattered leave() calls could:
         * lower_native_error_bail (every automatic bail), the VELO_AST_
         * FAIL arm (an explicit `fail`, examples/fallible_generator.velo's
         * velo_user_capped) and the VELO_AST_RETURN bare-return arm above
         * all take it too, gated on cg->in_gen_eager. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod,
                             task_ret_struct(cg, task), NULL,
                             task_ret_type(task), (int)task_ret_ctype(cg, task),
                             NULL));
        cx_push(cg, fn, cx_text(cg, "velo__gen_ret;\n"));
        if (cg->trace_gen) {
            /* --trace-gen: the EAGER instance -- minted on
             * entry, its arguments already bound (the VM's gen_collect_into
             * mints after popping them); parent 0, as the VM's. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo_gen_trace_t velo__gtr = {0};\n"));
            cx_push(cg, fn,
                    cg_gen_trace_mint(cg, task, "&velo__gtr",
                                      VELO_GEN_TRACE_EAGER, "0"));
        }
        /* UNCONDITIONAL: the VM's gen_pull enters the counter
         * for every collect, so the eager form does too -- gating it on
         * native_has_fallible let an eager collect that recurses through
         * its own body (`xs: List[int] = cd(n - 1)`) run to any depth
         * natively while the VM faulted at 200. program_has_generator is
         * a native_has_fallible disjunct, so the latch the refusal writes
         * always exists here. */
        assert(cg->native_has_fallible);
        {
            /* cg->in_gen_eager is already false here — it was reset right
             * after the body-building loop above, well before this
             * runs — so this failure bail (nothing was entered: there is
             * nothing to leave) takes lower_native_error_bail's ordinary
             * direct-return arm, not the in_gen_eager one. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "if (!velo_gen_depth_enter()) {\n"));
            cg->indent++;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo_cgfault_kind(velo__err, "
                                "VELO_LANG_FAULT_GEN_DEPTH);\n"));
            if (cg->trace_gen) {
                /* --trace-gen: this bail leaves before velo__gen_leave, so
                 * the refused collect's fault and free are written here
                 * (the VM's gen_pull refusal + gen_collect_into's arm). */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 "velo_gen_trace_outcome(&velo__gtr, %d); "
                                 "velo_gen_trace_free(&velo__gtr, %d);\n",
                                 VELO_GEN_TRACE_FAULT,
                                 VELO_GEN_TRACE_WHY_FAULT));
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, lower_native_error_bail(cg, mod));
            cg->indent--;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
    }
    cx_push(cg, fn, lower_call_mark(cg));
    cx_push(cg, fn, body);
    if (task->is_generator && !cg->failed) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__gen_ret = "));
        cx_push(cg, fn, cg_gen_acc_value(cg, mod, task));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "goto velo__gen_leave;\n"));
        /* No indent() before the label, matching velo__terminate:'s own
         * emission (codegen_async.c / codegen.c) — labels sit at column 0
         * and cg->indent is untouched, so the statements after it (below)
         * keep using the function-body level exactly as they already do
         * after velo__terminate:. */
        cx_push(cg, fn, cx_text(cg, "velo__gen_leave:;\n"));
        /* --trace-gen: the collect's outcome and end, every exit having
         * funnelled here. */
        cx_push(
            cg, fn,
            cg_gen_trace_collect_end(cg, task, "velo__gen_ret.velo__is_err"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_gen_depth_leave();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "return velo__gen_ret;\n"));
    }
    cg->indent = 0;
    cx_push(cg, fn, cx_text(cg, "}\n\n"));
    cx_write(cg, fn);
    if (cg->ll_per_call && !cg->failed) {
        cg->ll_per_call = false; /* the wrapper has the task's own name */
        if (cg_task_ll_dests(cg, task) != 0) {
            emit_ll_call_wrapper(cg, mod, task, owner, true);
        }
        emit_ll_call_wrapper(cg, mod, task, owner, false);
    }
    cg_alloc_off(cg);
    cg->locals = NULL;
    cg->cur_native_task = NULL;
    cg->call_rewinds = false;
    cg->call_carries = false;
    cg->ll_per_call = false;
    local_set_free(&locals);
}

/* Emit @p task's native C — one task, one emission: generic specializations
 * arrive as separate CONCRETE clones, named by the front end at clone time. */
void
emit_native_task(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                 const velo_ast_node_t *owner)
{
    if (task->lead_comment != NULL) {
        emit_source_comment(cg, task->lead_comment, task->lead_comment_len);
    }
    emit_doc_comment(cg, task->doc, task->doc_len);
    /* Every task reaching emission is a concrete clone (generic originals
     * are removed by front-end monomorphization; the gate's defensive arm
     * declines any survivor). */
    emit_native_task_one(cg, mod, task, owner);
    if (owner == NULL && cg_task_is_par_chunk(task)) {
        emit_par_wrapper(cg, mod, task);
    }
}

/* True if @p task is the program ENTRY — named `main`, in the MAIN module.
 *
 * Both halves, and the module half is not belt-and-braces. An imported module
 * may declare its own `main` (the loader's duplicate reject is per module, so
 * two modules may share a name), and such a task is not an entry
 * point: nobody can run geometry.velo by importing it. It is an ordinary task
 * that happens to be called main, and it emits as `velo_user_geometry___main`
 * like any other.
 *
 * Reading only the NAME made every one of this predicate's callers answer for
 * the wrong task — it decides who gets the ENTRY WRAPPER (whose C names the
 * host driver hardcodes and so cannot be qualified), who is unconditionally
 * reachable, and whose return type picks VELO_CG_MAIN_KIND. Two `main`s meant
 * two `velo_user_main___I___task_t` definitions and C that would not compile,
 * while the VM ran the right one. The same trade as the by-name lookups above,
 * and the entry is `mod_id == 0` for the same reason its symbol is
 * unqualified: the main module keeps mod_id 0 even when a module imports
 * it back through a cycle (the checker refuses any use of its entry from
 * there). */
bool
is_main_task(const velo_ast_node_t *task)
{
    return task->mod_id == 0 && task->text_len == 4 &&
           memcmp(task->text, "main", 4) == 0;
}

/* An entry of this unit: `main`, or in module mode a `@module_task`. In every
 * other mode a marked task is an ordinary one nothing calls. The checker has
 * refused any call or spawn of an entry, so an entry has no plain symbol. */
bool
is_entry_task(const cg_t *cg, const velo_ast_node_t *task)
{
    return is_main_task(task) ||
           (cg->module_mode && velo_lang_meta_is_module_task(task));
}

/* The entry task's `args: str` parameter (EMB5), or NULL if it declares none.
 *
 * The C backend's twin of the checker's entry rule, which admits exactly
 * `main()` and `main(args: str)` — so by the time any emitter asks, a non-NULL
 * answer means a single normal `str` parameter and nothing else.
 *
 * ONE PREDICATE, SEVERAL READERS, and they must not drift because several are
 * halves of one another:
 *   - emit_native_main_task's and emit_native_async_struct's STRUCTS — the
 *     `velo__args` member exists only for a module-mode entry that has this
 *     parameter;
 *   - emit_native_main_task's PROLOGUE — the `velo_cgstr *` declaration a SYNC
 *     entry's body reads;
 *   - codegen_async.c's start-once block — the same fill for an ASYNC entry,
 *     whose parameter is a task-struct MEMBER restored at every resume rather
 *     than a local;
 *   - emit_module_surface's FACTORY — the copy that fills the member the
 *     struct declared;
 *   - emit_native_program's string latch — the helpers and includes the fills'
 *     velo_cg_extern_str needs (and, through native_uses_arena, the arena
 *     itself), which no walk of the BODY can see when `args` is the program's
 *     only string.
 * A member emitted on one condition and filled on another is this backend's
 * most expensive recorded defect class, and THIS SLICE PAID IT: the async arm
 * was missed at first, so an async `main(args: str)` declared the member,
 * hoisted it, restored it at every resume — and never filled it. Nothing failed
 * to compile; the emitted program SEGFAULTED (parity rc=139 against a VM that
 * printed the right answer). Hence one predicate, and hence its declaration in
 * codegen_stmt_internal.h rather than a second copy in the async file. It
 * returns the NODE rather than a bool because three readers need the
 * parameter's spelling, not just its existence.
 *
 * IT TESTS THE PARAMETER'S SHAPE ITSELF, and must: the checker's entry rule
 * runs in check_program's TOP-LEVEL items loop, so it never sees a STRUCT
 * METHOD — and `is_main_task` reads only `mod_id` and the name, so a
 * `def main(self, …)` inside a struct satisfies it. emit_native_async_run IS
 * called on method nodes, so without these terms a one-parameter method named
 * `main` would have its RECEIVER identified as the argument line and the
 * start-once block would emit `velo__t->self = velo_cg_extern_str(…)`,
 * clobbering it with a string. That is unreachable today — three separate
 * is_main_task-keyed declines block every route — but every one of them is the
 * SAME over-broad name predicate, so the guard is a coincidence rather than a
 * fence. `p->a == NULL` is what closes it: `self` carries no annotation, and
 * the checker's entry rule requires one. */
const velo_ast_node_t *
entry_args_param(const cg_t *cg, const velo_ast_node_t *task)
{
    if (task == NULL || !is_entry_task(cg, task) || task->items.count != 1) {
        return NULL;
    }
    const velo_ast_node_t *p = task->items.items[0];
    if (p == NULL || p->aux != VELO_AST_PARAM_NORMAL || p->b != NULL ||
        p->a == NULL) {
        return NULL;
    }
    return p;
}

/* Does entry_args_param's PARAMETER (a non-NULL one, already established by
 * the caller) name `List[str]` rather than `str`? The checker
 * (annotation_is_str_list) has already told the two apart by the time this
 * runs, so this is the codegen-side re-test that decides which of the TWO
 * native shapes (a `velo_cgstr *` from velo_cg_extern_str, or a
 * `velo_list_i64 *` of them) the member/prologue/factory readers below must
 * each build — the reason entry_args_param itself stays shape-agnostic
 * (every OTHER reader of it only needs "is there a parameter", never which
 * kind). Reuses extern_type_is_str_list's exact SPELLING (name + arity), the
 * same test the `@extern` List[str] boundary already asks — including that
 * test's OWN omission of the unqualified-name check (`ty->a == NULL`)
 * annotation_is_str_list carries: harmless here for the same reason it is
 * there, and more so — this runs strictly AFTER the checker has already
 * accepted the program under its own (stricter) unqualified-name rule, so a
 * module-qualified `mod.List[str]` naming an entry parameter never reaches
 * this function at all. */
bool
entry_args_is_list(const velo_ast_node_t *param)
{
    return param != NULL && extern_type_is_str_list(param->a);
}

/* THE ARGV-LIST PROLOGUE: build a `velo_list_i64 *` of one
 * `velo_cgstr *` per command-line argument from velo_os_argc()/argv(), and
 * assign it to @p lhs_prefix followed by @p param's own identifier. ONE
 * HELPER, TWO CALLERS — the same reason entry_args_param's own doc gives for
 * the `str` form having one: a member emitted on one condition and filled on
 * another is this backend's most expensive recorded defect class, and the async
 * caller must fill it too.
 *
 * @p lhs_prefix is "" for the sync entry (a bare local `NAME`) or
 * "velo__t->" for the async entry (a persisted struct member) — the two
 * lowerings put the parameter in different places for the same reason the
 * `str` form's own two callers do (see entry_args_param's doc): a sync entry
 * declares it as a LOCAL, an async entry restores it from a task-struct
 * MEMBER on every resume. @p declare prepends the `velo_list_i64 *` type to
 * the FIRST line, for the sync caller that has not declared the local yet;
 * the async caller's member is already declared by the generic locals pass
 * (collect_async_locals treats every param as a persisted local), so it
 * passes false and only ASSIGNS.
 *
 * @p arena_expr is the arena C expression already in scope at the caller's
 * own point in its prologue: the sync entry's `velo__arena` alias, or the
 * async entry's `&velo__t->velo__arena` (spelled out because its own alias
 * is not declared until after the start-once block this fill lives in). */
void
emit_entry_argv_list_fill(cg_t *cg, cx_node_t *fn, const char *lhs_prefix,
                          bool declare, const velo_ast_node_t *param,
                          const char *arena_expr)
{
    cx_push(cg, fn, cx_indent(cg));
    if (declare) {
        cx_push(cg, fn, cx_text(cg, "velo_list_i64 *"));
    }
    cx_push(cg, fn, cx_text(cg, lhs_prefix));
    cx_push(cg, fn, cx_ident(cg, param->text, param->text_len));
    cx_push(cg, fn, cx_text(cg, " = velo_cglist_i64_new("));
    cx_push(cg, fn, cx_text(cg, arena_expr));
    cx_push(cg, fn, cx_text(cg, ", (const int64_t *)0, 0);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int64_t velo__argn = velo_os_argc();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "for (int64_t velo__argi = 0; velo__argi < "
                        "velo__argn; velo__argi++) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_cglist_i64_append("));
    cx_push(cg, fn, cx_text(cg, arena_expr));
    cx_push(cg, fn, cx_text(cg, ", "));
    cx_push(cg, fn, cx_text(cg, lhs_prefix));
    cx_push(cg, fn, cx_ident(cg, param->text, param->text_len));
    cx_push(cg, fn, cx_text(cg, ", (int64_t)(uintptr_t)velo_cg_extern_str("));
    cx_push(cg, fn, cx_text(cg, arena_expr));
    cx_push(cg, fn, cx_text(cg, ", velo_os_argv(velo__argi)));\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* The int a module entry's `main` hands the status: its own value when it
 * returns an int, 1 for an error half, 0 for anything else. */
static void
emit_module_result_status(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task)
{
    const struct velo_lang_type *rt = task_ret_type(task);
    bool errunion = task_ret_ctype(cg, task) == CT_ERRUNION;
    const struct velo_lang_type *ok = errunion ? eu_ok_type(rt) : rt;
    bool int_value = ok != NULL && ok->kind == VELO_LT_INT &&
                     !(errunion && eu_ok_is_none(rt));
    if (errunion) {
        cx_push(cg, fn,
                cx_text(cg, "velo__t->velo__result.velo__is_err ? 1 : "));
    }
    if (int_value) {
        cx_push(cg, fn,
                cx_text(cg, errunion ? "(int64_t)velo__t->velo__result.velo__ok"
                                     : "(int64_t)velo__t->velo__result"));
    } else {
        cx_push(cg, fn, cx_text(cg, "0"));
    }
}

void
emit_module_result_finish(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task)
{
    bool fallible = cg->native_has_fallible;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(
        cg, fn,
        cx_text(cg, "velo_cgmodule_finish(&velo__t->velo__module_result, "));
    emit_module_result_status(cg, fn, task);
    cx_push(cg, fn,
            cx_text(cg, fallible ? ", velo__t->velo__status, "
                                 : ", VELO_SUCCESS, "));
    cx_push(cg, fn,
            cx_text(cg, task_ret_ctype(cg, task) == CT_ERRUNION
                            ? "velo__t->velo__err_msg, "
                            : "NULL, "));
    cx_push(cg, fn,
            cx_text(cg, fallible ? "velo_cg_fault_site(velo__t->"
                                   "velo__fault_site), "
                                   "velo__t->velo__fault_msg, "
                                 : "NULL, NULL, "));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__module_cancelled);\n"));
}

void
emit_module_cancel_note(cg_t *cg, cx_node_t *fn)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__self->sched_state == "
                        "VELO_TASK_STATUS_TERMINATING) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    velo__t->velo__module_cancelled = true;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* The @p i-th error struct main's error line can name: @p edecl itself, or
 * variant @p i of a multi-error union. Sets its runtime tag and render
 * descriptor; false after a latched failure. */
static bool
main_error_variant(cg_t *cg, const velo_ast_node_t *edecl, size_t i,
                   const velo_ast_node_t **vd, int32_t *tag, uint32_t *ix)
{
    *vd = edecl;
    *tag = 0;
    if (edecl->kind == VELO_AST_SUM_DECL) {
        const velo_ast_node_t *v = edecl->items.items[i];
        *vd = find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
        if (*vd == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a main error variant could not be resolved for its "
                    "render");
            return false;
        }
        *tag = struct_index(cg, *vd);
    }
    *ix = cg_render_desc_struct(cg, (*vd)->mod_id, *vd);
    return *ix != UINT32_MAX;
}

/* Emit main's ERROR-HALF RENDER into @p fn's terminate: block,
 * called BEFORE anything else there — while the arena/pools `velo__result`'s
 * error struct lives in are still intact. The line is
 * THE walker's (velo_lang_render_main_error, render.h): one call of the
 * unit's `velo__render_main_error` helper (codegen_render_desc.c), which
 * renders "<TypeName>: <__str__ text>" through the render ops' `__str__`
 * dispatcher -- or the opaque "#<TypeName>" with no `__str__` -- into a
 * plain heap buffer (`velo__t->velo__err_msg`) the DRIVER reads once
 * `velo_arena_fini` has run: the same "render before teardown" rule, and the
 * same call, as the VM's twin (vm_render.inc's lang_vm_render_main_error). Sets
 * `velo__err_msg` to NULL when the OK half was returned, so the driver's ONE
 * test is `!= NULL`.
 *
 * program_is_native's own gate (codegen_decline.c) already refused a program
 * whose error struct (or any variant of a multi-error union, rendered through
 * a switch on the runtime tag) has a `__str__` that parks (the dispatcher
 * calls it as a plain C function).
 *
 * A `__str__` THAT ITSELF FAULTS (review Blocker) latches this
 * task's `velo__status`; the walker falls back to the opaque form and the
 * helper CLEARS the latch, so the driver reports this line and not a
 * generic runtime fault -- the VM's own degrade rule. */
void
emit_main_error_render(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task)
{
    const struct velo_lang_type *rt = tsubst_resolve(task_ret_type(task));
    const velo_ast_node_t *edecl = rt != NULL ? rt->sdecl : NULL;
    assert(edecl != NULL);
    bool is_sum = edecl->kind == VELO_AST_SUM_DECL;

    /* A FAULT latched after main chose its error half (a defer that
     * faulted on the way out) wins: the VM renders the error
     * line only when its status is still SUCCESS, and the render's own
     * latch-clear (rd_emit_main_error_def) would otherwise erase the fault
     * the driver must report. Skipped, velo__err_msg stays NULL and the
     * driver's fault arm reports it. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, cg->native_has_fallible
                            ? "if (velo__t->velo__result.velo__is_err && "
                              "velo__t->velo__status == VELO_SUCCESS) {\n"
                            : "if (velo__t->velo__result.velo__is_err) {\n"));
    cg->indent++;
    if (is_sum) {
        /* A multi-error union: the variant is a runtime fact, so the line
         * is picked by the error cell's tag (the declaration index every sum
         * dispatch uses). */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "switch (velo__t->velo__result.velo__err."
                            "velo__tag) {\n"));
    }
    size_t nvar = is_sum ? edecl->items.count : 1;
    for (size_t i = 0; i < nvar; i++) {
        const velo_ast_node_t *vd;
        int32_t tag;
        uint32_t ix;
        if (!main_error_variant(cg, edecl, i, &vd, &tag, &ix)) {
            return; /* latched */
        }
        if (is_sum) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "case %d:\n", (int)tag));
            cg->indent++;
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cg_render_main_error_call(cg, ix, vd,
                                          method_of(vd, "__str__", 7) != NULL));
        if (is_sum) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "break;\n"));
            cg->indent--;
        }
    }
    if (is_sum) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "default:\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__err_msg = NULL;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "break;\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__err_msg = NULL;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* Emit `main` as a real, runnable Velo task: a header-embedding struct with a
 * native-scalar result, and a run_fn that dispatches like any hand-written task
 * (INFO / lifecycle switch / terminate) and returns VELO_TASK_STATUS_SUCCESS —
 * "done" — with the computed value in `velo__result`. The body is native C
 * scalars. */
void
emit_native_main_task(cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    if (task->lead_comment != NULL) {
        emit_source_comment(cg, task->lead_comment, task->lead_comment_len);
    }
    emit_doc_comment(cg, task->doc, task->doc_len);
    cg_ctype_t ret = task_ret_ctype(cg, task);
    cx_node_t *fn = cx_seq(cg);
    cx_push(cg, fn, cx_text(cg, "typedef struct {\n"));
    cx_push(cg, fn, cx_text(cg, "    velo_task_header_t velo__header;\n"));
    if (native_uses_arena(cg)) {
        /* The per-run arena that owns every struct value; bulk-freed on
         * terminate (structs never escape the task, so nothing outlives it). */
        cx_push(cg, fn, cx_text(cg, "    velo_arena_t velo__arena;\n"));
    }
    if (cg_task_has_ll(cg, task)) {
        /* The LONG-LIVED arena: what a long-lived store keeps outlives
         * the pass that made it (exit_plan.h's ll_stores). */
        cx_push(cg, fn, cx_text(cg, "    velo_arena_t velo__ll;\n"));
    }
    if (cg->native_has_files) {
        /* The File pool that owns every open()/stdin() handle; closed + freed
         * on terminate. Zero-initialised with the calloc'd task struct. */
        cx_push(cg, fn,
                cx_text(cg, "    velo_lang_file_pool_t velo__files;\n"));
    }
    if (cg->native_has_channels) {
        /* The channel pool owning every Chan() minted from SYNC code (the
         * async task structs carry their own); freed on terminate,
         * zero-initialised with the calloc'd task struct. */
        cx_push(cg, fn, cx_text(cg, "    velo_chan_pool_t velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        /* The Socket pool (fallible connect()/listen() handles reached from
         * SYNC code — the async task structs carry their own); closed +
         * freed on terminate, zero-initialised with the calloc'd struct. */
        cx_push(cg, fn,
                cx_text(cg, "    velo_lang_socket_pool_t velo__sockets;\n"));
    }
    /* THE MODULE CALLER'S ARGUMENT LINE (EMB5), copied into this task's own
     * allocation by the factory (emit_module_surface) and read by the prologue
     * below. MODULE MODE ONLY: a program-mode entry gets the same parameter
     * from velo_os_args_line, which needs no member — and an always-NULL member
     * in every emitted program would be a field whose one filler cannot exist.
     *
     * `const char *`, pointing INTO the trailing bytes of the task's own
     * allocation rather than at a separate malloc, which is what makes the
     * lifetime unconditional: `free(task)` reclaims the copy, so no destroy
     * path can leak it — including the ones that never run the body and so
     * never reach `velo__terminate` (velo_apps_module_command_run's
     * declares-that-it-parks guard destroys an undriven task; so does any host
     * that mints one and changes its mind). A `free()` at terminate would have
     * leaked on exactly those. */
    const velo_ast_node_t *args_param = entry_args_param(cg, task);
    if (cg->module_mode && args_param != NULL) {
        cx_push(cg, fn, cx_text(cg, "    const char *velo__args;\n"));
    }
    if (cg->module_mode) {
        cx_push(cg, fn,
                cx_text(cg,
                        "    velo_module_result_cell_t velo__module_result;\n"
                        "    bool velo__module_cancelled;\n"));
    }
    /* A None-returning (CT_VOID) main carries no result — `void velo__result`
     * is invalid C, and the driver reports None without reading it. A
     * FALLIBLE main (`-> T ! E`) is CT_ERRUNION, and ct_cname
     * does not know that shape (it names only the three plain scalars) — its
     * by-value C type is the per-instantiation velo_cgeu_* eu_cname_buf
     * names, exactly as any other fallible task's result would be.
     * program_is_native's gate already refused a program whose ok half
     * eu_cname_buf cannot name, so this call cannot fail here. */
    if (ret == CT_ERRUNION) {
        char eun[CG_CNAME_BUF_MAX];
        eu_cname_buf_in_task(cg, task_ret_type(task), eun, sizeof eun);
        cx_push(cg, fn, cx_textf(cg, "    %s velo__result;\n", eun));
        /* main's rendered error text, built at velo__terminate BEFORE the
         * arena/pools it was read through are freed (emit_main_error_render)
         * — heap-owned, not arena-owned, so it survives past that free for
         * the driver to read once velo_cg_run_task returns. NULL when the OK
         * half was returned. Never freed here: the process exits right after
         * the driver reads it (codegen_driver.c), same posture as every
         * other "the process is about to exit anyway" leak in this backend.
         */
        cx_push(cg, fn, cx_text(cg, "    char *velo__err_msg;\n"));
    } else if (ret != CT_VOID) {
        cx_push(cg, fn, cx_textf(cg, "    %s velo__result;\n", ct_cname(ret)));
    }
    if (cg->native_has_fallible) {
        /* The runtime-error latch, read by the host after the task drains; the
         * threaded `velo__err` aliases it, so a fault anywhere lands here. */
        cx_push(cg, fn, cx_text(cg, "    velo_error_code_t velo__status;\n"));
        /* WHERE that fault was, as an index into velo__sites[] (T2b). Copied
         * out of the thread-local slot at terminate, because the slot belongs
         * to the THREAD and the next task to run resets it.
         *
         * MEMBER, RESET and COPY ARE ONE SET, all three keyed on
         * `native_has_fallible` — the same flag velo__status itself uses, and
         * deliberately not a second axis: a member emitted on one condition and
         * written on another is the defect class this backend has paid for
         * repeatedly. The twins for an async task are in codegen_async.c. */
        cx_push(cg, fn, cx_text(cg, "    int32_t velo__fault_site;\n"));
        /* The fault's MESSAGE, the exact twin of the site field
         * just above — same copy-at-terminate reason, same MEMBER/RESET/COPY
         * grouping on the same flag. NULL when the fault latched through the
         * plain, not-yet-classified `velo_cgfault`/`velo_cgrt_fault`. */
        cx_push(cg, fn, cx_text(cg, "    const char *velo__fault_msg;\n"));
        /* ...and the message's OWN home when it was FORMATTED:
         * the take copies the bytes out of the thread's reusable formatting
         * buffer (velo_cgmsg_take), so the driver reading the field after
         * the engine drains never sees a later fault's text. */
        cx_push(cg, fn,
                cx_text(cg, "    char "
                            "velo__fault_msgbuf[VELO_CG_FAULT_MSG_MAX];\n"));
    }
    cx_push(cg, fn, cx_text(cg, "} "));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    cx_push(cg, fn, cx_text(cg, ";\n\n"));

    cx_push(cg, fn, cx_text(cg, "static velo_task_status_t\n"));
    cx_push(cg, fn, lower_async_run_name(cg, task));
    cx_push(cg, fn, cx_text(cg, "(velo_task_header_t *velo__self)\n{\n"));
    cg->indent = 1;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    cx_push(cg, fn, cx_text(cg, " *velo__t =\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    VELO_CONTAINER_OF(velo__self, "));
    cx_push(cg, fn, lower_async_type_name(cg, task));
    cx_push(cg, fn, cx_text(cg, ", velo__header);\n"));
    /* `(void)velo__t;` — NOT decoration, and not a demotion either.
     *
     * Every MEMBER of velo_user_main___I___task_t above is conditional
     * (velo__result on `ret != CT_VOID`, velo__status/velo__fault_site on
     * native_has_fallible, velo__args on module_mode, the file/socket pools and
     * the arena on their own flags), so the set of programs in which this
     * recovery is READ is a five-way disjunction. A `task main():` with no
     * state satisfies none of them and the declaration is then unused —
     * `-Wunused-variable`, which tools/codegen_parity.cflags leaves FATAL
     * because it is the dropped-manifest class.
     *
     * Computing "is velo__t used" here would be a SIXTH copy of that
     * disjunction, on its own axis, drifting the moment a member is added —
     * the exact defect shape this backend has paid for repeatedly. The cast
     * has no such axis: it is correct for every member set, including the ones
     * that do not exist yet. One line, no codegen decision, zero runtime cost.
     *
     * The async twin (codegen_async.c) is deliberately NOT given one: an async
     * task parks, so its struct always carries state, and since H1 the unit
     * harness compiles every case under these flags — a regression there is now
     * a red test rather than an argument. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "(void)velo__t;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "VELO_TASK_INFO(0, 1, 0, \""));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_text(cg, "\", \"generated int task\");\n"));
    if (cg->module_mode) {
        emit_module_cancel_note(cg, fn);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "switch (velo__self->sched_state) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_INFO:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    tl_velo_task_info = &velo__task_info;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    return VELO_TASK_STATUS_SUCCESS;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_INIT:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_READY:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    break;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "case VELO_TASK_STATUS_TERMINATING:\n"));
    if (cg->native_has_fallible) {
        /* THIS ARM NEEDS ITS OWN RESET (T2b): it jumps past the one below, so
         * without it a terminate-signal entry would copy whatever site the
         * PREVIOUS task on this thread left into this task's field. Harmless
         * today only because this path never latches velo__status, so the host
         * never reads the field — a coupling nothing enforces. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo_cgsite_reset();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo_cgmsg_reset();\n"));
        cx_push(cg, fn, cx_indent(cg));
    }
    /* AND ITS OWN LATCH BINDING, for exactly the reason above: this arm jumps
     * past the emit_err_bind below, so without it a terminate-signal entry runs
     * cleanup with the PREVIOUS task's binding still installed — and an arena
     * OOM in cleanup would then latch into a task that has ended.
     * Latent, since this task's terminate label allocates nothing (it is a
     * fault-site copy plus velo_arena_fini, and any `defer` body is inlined
     * BEFORE the goto). Emitted anyway, because "bound at every task entry" is
     * the invariant cgrt.h states and a latent hole in it is one edit away from
     * real. It writes the latch's address directly: `velo__err` is not declared
     * until after the switch. The async twin needs no such line — its
     * TERMINATING case `break`s through the ordinary entry path. */
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo_cgerr_bind(&velo__t->velo__status);\n"));
        cx_push(cg, fn, cx_indent(cg));
    } else if (native_uses_arena(cg)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo_cgerr_bind(NULL);\n"));
        cx_push(cg, fn, cx_indent(cg));
    }
    cx_push(cg, fn, cx_text(cg, "    goto velo__terminate;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "default:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    VELO_TASK_FAIL(velo__self);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));

    if (cg->native_has_fallible) {
        /* Start this task's run with no fault site latched (T2b). The slot is
         * per-THREAD, so without this a task would inherit the site of a
         * previous task's fault and report the wrong line for its own.
         *
         * The TERMINATING arm above resets separately because it jumps past
         * here. The async twin needs no such split: its TERMINATING case
         * `break`s through one reset, and its terminate COPY is first-wins
         * into the task's own field, so a re-entry cannot clear a site that is
         * already being reported. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgsite_reset();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgmsg_reset();\n"));
    }

    /* Bring up the struct arena once (the task runs to completion in one slice
     * — it never suspends — so a single init/fini pair brackets the whole run)
     * and alias it as `velo__arena` so the body's construction / call emission
     * is uniform with the helper functions. */
    if (native_uses_arena(cg)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_init(&velo__t->velo__arena, 0);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_text(cg, "velo_arena_set_counted(&velo__t->velo__arena);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_t *velo__arena = &velo__t->velo__arena;"
                            "\n"));
        cx_push(cg, fn, cx_indent(cg));
        /* main may declare a struct yet construct none itself (all struct use
         * in an uncalled helper); keep the alias -Werror-clean for downstream.
         */
        cx_push(cg, fn, cx_text(cg, "(void)velo__arena;\n"));
    }
    if (cg_task_has_ll(cg, task)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_init(&velo__t->velo__ll, 0);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_set_counted(&velo__t->velo__ll);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_tail_link(&velo__t->velo__arena, "
                            "&velo__t->velo__ll);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_t *velo__ll = &velo__t->velo__ll;\n"));
    }
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_file_pool_t *velo__files = "
                            "&velo__t->velo__files;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__files;\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_chan_pool_t *velo__chans = "
                            "&velo__t->velo__chans;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_socket_pool_t *velo__sockets = "
                            "&velo__t->velo__sockets;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__sockets;\n"));
    }

    /* The error latch lives in the task struct's velo__status (the host reads
     * it after the task drains); `velo__err` aliases it, so every threaded
     * helper and checked division latches into the same slot. */
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__status = VELO_SUCCESS;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_error_code_t *velo__err = "
                            "&velo__t->velo__status;\n"));
        cx_push(cg, fn, cx_indent(cg));
        /* main has no entry guard, so if its fallible op lives in an uncalled
         * helper the alias goes unread; keep it -Werror-clean (as with the
         * arena above). */
        cx_push(cg, fn, cx_text(cg, "(void)velo__err;\n"));
    }
    emit_err_bind(cg, fn);

    /* THE ENTRY'S ARGUMENT LINE (EMB5), declared under the parameter's own
     * spelling so the body's reads of `args` resolve to it with no rewriting —
     * a parameter is not a local, so nothing else in this function declares it.
     *
     * ONE HELPER PER SHAPE, TWO SOURCES EACH. The `str` shape's helper is
     * velo_cg_extern_str — this backend's single copy of "a C string crosses
     * into velo", already used by every `@extern` that returns a `str`. It
     * COPIES the bytes into this task's arena and maps NULL to "" — so the
     * emitted string is arena-owned like every other, nothing aliases a
     * buffer the task does not control, and the empty case needs no separate
     * arm on either side.
     *
     * The two sources are the same rule read by two callers. In MODULE mode
     * the caller is the shell and the line is its own, VERBATIM (internal
     * spacing and all), copied into the task by the factory. Otherwise the
     * caller is the command line, and velo_os_args_line JOINS the recorded
     * argv — which is why the two are documented as different renderings of
     * "the caller's argument line" rather than as one string: the shell
     * never split its line, and `exec` already split the program's. */
    if (args_param != NULL && entry_args_is_list(args_param)) {
        /* `main(args: List[str])`, the SYNC entry's local
         * form — emit_native_async_run's start-once block is the async twin,
         * sharing emit_entry_argv_list_fill (see its own doc) in program mode
         * and the tokenizer in module mode.
         *
         * TWO SOURCES, TWO HELPERS, because they are not two renderings of
         * one algorithm the way the `str` shape's two callers are: PROGRAM
         * mode already HAS a split argv (the OS gave it one), so
         * emit_entry_argv_list_fill reads velo_os_argc()/argv(i) straight —
         * one element per copied C string, no scanning. MODULE mode has only
         * the shell's unsplit line (`velo__t->velo__args`, the same member
         * the `str` form reads), so it needs an actual TOKENIZER
         * (velo_cg_tokenize_list, cgobj.h) to produce one: runs of
         * whitespace collapse, and sh's quotes make a word hold a blank or
         * be empty (that helper's own doc). */
        if (cg->module_mode) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "velo_list_i64 *"));
            cx_push(cg, fn,
                    cx_ident(cg, args_param->text, args_param->text_len));
            cx_push(cg, fn,
                    cx_text(cg, " = velo_cg_tokenize_list(velo__arena, "
                                "velo__t->velo__args);\n"));
        } else {
            emit_entry_argv_list_fill(cg, fn, "", true, args_param,
                                      "velo__arena");
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)"));
        cx_push(cg, fn, cx_ident(cg, args_param->text, args_param->text_len));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    } else if (args_param != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgstr *"));
        cx_push(cg, fn, cx_ident(cg, args_param->text, args_param->text_len));
        cx_push(cg, fn,
                cx_text(cg, cg->module_mode
                                ? " = velo_cg_extern_str(velo__arena, "
                                  "velo__t->velo__args);\n"
                                : " = velo_cg_extern_str(velo__arena, "
                                  "velo_os_args_line());\n"));
        /* (void)-GUARDED, exactly as `velo__arena` and the pool aliases three
         * blocks above are, and for the reason this file keeps re-learning:
         * DECLARING a parameter is not USING it. `task main(args: str)` that
         * never mentions `args` is a perfectly ordinary program — an author
         * writes the signature first — and without this line the emitted unit
         * fails to compile under -Werror=unused-variable while `--emit-c`
         * still exits 0, which is the "emission alone cannot see uncompilable
         * C" class by construction. Measured: parity.sh exit 4. Both modes,
         * one site, because the declaration above is one site.
         *
         * The ASYNC entry needs no counterpart: its parameter is a struct
         * member, and the park path's save-back is a use. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)"));
        cx_push(cg, fn, cx_ident(cg, args_param->text, args_param->text_len));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }

    local_set_t locals = {0};
    collect_locals(cg, mod, task->b, &locals);
    cg->locals = &locals;
    /* Body FIRST (minting allocations), declarations after — see
     * emit_native_task_one. */
    cg_alloc_reset(cg);
    cg->in_native_main_task = true;
    cg->cur_native_task = task;
    cg->n_eu_defers = 0;
    cg->in_eu_defer_body = 0;
    cg->eu_defer_entry_loop_depth = 0;
    cg->sync_loop_chain = NULL; /* no enclosing loop yet either */
    cg->n_domain_marks = 0;     /* not inside a Domain body */
    cx_node_t *body = cx_seq(cg);
    for (size_t i = 0; i < task->b->items.count && !cg->failed; i++) {
        cx_push(cg, body, lower_native_stmt(cg, mod, task->b->items.items[i]));
    }
    if (cg->n_eu_defers > 0 && !body_ends_terminal(task->b)) {
        cx_push(cg, body, lower_eu_defer_bodies(cg, mod, false));
    }
    if (!body_ends_terminal(task->b)) {
        /* The nested-return / definite-return fall-off bail; for main this
         * is the terminate jump (see the sync-task twin above, whose doc
         * carries the full reasoning — fallible, a checker-total construct
         * the C compiler cannot itself prove exhaustive, or a `None ! E`
         * ok exit). */
        cx_push(cg, body, cx_indent(cg));
        cx_push(cg, body, lower_native_error_bail(cg, mod));
    }
    cg->in_native_main_task = false;
    cg->cur_native_task = NULL;
    for (size_t i = 0; i < locals.count; i++) {
        uint32_t nlen = (uint32_t)strlen(locals.names[i]);
        bool any = false;
        for (cg_alloc_t *a = cg->alloc_head; a != NULL; a = a->next) {
            if (a->len != nlen || memcmp(a->name, locals.names[i], nlen) != 0 ||
                a->is_param) {
                continue;
            }
            any = true;
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_delegate2(cg, cx_emit_native_type, mod, a->sdecl, NULL,
                                 a->ltype, a->ct, NULL));
            cx_push(cg, fn, cg_alloc_spelling(cg, a, a->name, a->len));
            cx_push(cg, fn,
                    cx_textf(cg, " = %s;\n", ct_zero((cg_ctype_t)a->ct)));
        }
        if (any) {
            continue;
        }
        const velo_ast_node_t *sdecl = NULL;
        const struct velo_lang_type *ltype = NULL;
        cg_ctype_t lt = native_local_type(cg, mod, task, locals.names[i], nlen,
                                          &sdecl, &ltype);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, sdecl, NULL, ltype,
                             (int)lt, NULL));
        /* An IDENT node (a C-keyword name gets its `_` suffix), arena-copied
         * so the node never borrows the freed local_set_t. */
        cx_push(cg, fn, cx_copy_n(cg, CX_IDENT, locals.names[i], nlen));
        cx_push(cg, fn, cx_textf(cg, " = %s;\n", ct_zero(lt)));
    }
    cx_push(cg, fn, body);

    cx_push(cg, fn, cx_text(cg, "velo__terminate:\n"));
    if (ret == CT_ERRUNION) {
        /* FIRST — before anything below can free the arena/pools main's
         * (possible) error struct lives in. */
        emit_main_error_render(cg, fn, task);
    }
    if (cg->native_has_fallible) {
        /* Take the fault site out of the thread-local slot before anything
         * else can reset it (T2b). FIRST-WINS on the struct field, because
         * terminate can be re-entered — cleanup may suspend — and by then the
         * slot has been reset. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__fault_site == 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo__t->velo__fault_site = "
                            "velo_cgsite_get();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        /* The message's twin take, same first-wins reason. A SEPARATE flag
         * (not folded into the site's `== 0` guard above): the site can be 0
         * (unpositioned) on a program whose fault DOES carry a message, so
         * guarding the message copy on the site would drop it. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "if (velo__t->velo__fault_msg == NULL) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo__t->velo__fault_msg = "
                            "velo_cgmsg_take(velo__t->velo__fault_msgbuf);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    if (cg->native_has_emit) {
        /* Before the arena dies: the envelopes live in it, and the fini
         * must run while nothing fires the stub (the loops have quit —
         * the documented order). */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_cgrt_emit_fini(velo__emit_host, "
                            "velo__emit_host_id, &velo__emit_envs);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__emit_host = NULL;\n"));
    }
    /* Free the arena (and every struct in it) once. Idempotent + zero-arena
     * safe, so a bare TERMINATING probe that skips straight here is fine; the
     * scalar result was already copied out, so it survives the free. */
    if (native_uses_arena(cg)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_arena_fini(&velo__t->velo__arena);\n"));
    }
    if (cg_task_has_ll(cg, task)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_arena_fini(&velo__t->velo__ll);\n"));
    }
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_file_pool_free(&velo__t->velo__files);"
                            "\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_chan_pool_free(&velo__t->velo__chans);"
                            "\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg,
                        "velo_lang_socket_pool_free(&velo__t->velo__sockets);"
                        "\n"));
    }
    if (cg->module_mode) {
        emit_module_result_finish(cg, fn, task);
    }
    if (cg->module_mode && cg->native_has_fallible) {
        /* UNBIND, and only in module mode — the same rule emit_export_wrapper
         * states for its stack latch, reaching a case that would be out of
         * range. The binding names `&velo__t->velo__status`, and in every other
         * mode the task outlives the thread: a driver's entry task is freed at
         * process teardown, so a slot still pointing into it is harmless. A
         * MODULE task is different — its HOST frees it (velo_task_destroy in
         * velo_apps_module_command_run) right after the drive returns — so the
         * thread-local would be left pointing into freed memory until the next
         * task's entry rebinds it.
         *
         * H3 is what made this the common case rather than a curiosity: before
         * it, an arena-using module unit bound NULL, which is a safe resting
         * state; now every allocating module command binds its own struct.
         * Nothing dereferences the stale pointer today (every generated run_fn
         * rebinds at entry before its first velo_cgalloc), so this closes a
         * hazard rather than a live bug — which is also why it is scoped to
         * module mode instead of changing the `--emit-c` text every
         * codegen-parity case pins. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgerr_bind(NULL);\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "return VELO_TASK_STATUS_SUCCESS;\n"));
    cg->indent = 0;
    cx_push(cg, fn, cx_text(cg, "}\n\n"));
    cx_write(cg, fn);
    cg_alloc_off(cg);
    cg->locals = NULL;
    local_set_free(&locals);
}
