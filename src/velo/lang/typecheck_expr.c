/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_expr.c
 * @brief Expression checking: spawn, check_expr and the expression switch.
 *
 * Split out of typecheck.c (mechanical move, no logic changes): `spawn`
 * (dotted task signatures, TLS results, moved arguments), check_expr with its
 * attribute and index arms, and the big expression switch (check_expr_impl).
 * The operators (typecheck_expr_ops.c), the lambdas, literals, joins and
 * expected-type checking (typecheck_expr_literal.c) and the error-union forms
 * (typecheck_expr_errors.c) are its satellites. See typecheck.c's own
 * top-of-file doc for the two-pass checker this file is a satellite of.
 */

#include <stdbool.h>
#include <stdint.h> /* UINT16_MAX: a module id */
#include <stdlib.h> /* realloc: the armed-argument stack; malloc */
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_own_text: the `__name__` literal */
#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/crossing.h" /* the E1 / E5 cells (mark_moved_spawn_args, spawn_result_ok) */
#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/mangle.h"
#include "velo/lang/meta.h"
#include "velo/lang/prelude.h" /* velo_prelude_call_is_flatten, the path */
#include "velo/lang/stdlib.h"  /* velo_lang_stdlib_source */
#include "velo/lang/string.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h" /* enum iteration */
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/typecheck_stmt_internal.h" /* loop_unpack_is_struct */

/* The tc_sig_t a MODULE-DOTTED spawn callee `m.f` names, resolved
 * exactly the way check_call's own plain dotted-CALL arm resolves one —
 * module_lookup (an `import m` qualifier the base names, not a local it
 * shadows) then module_member_sig on the member — or NULL when @p tgt is not
 * that shape at all, or is but the module/member does not resolve. This is
 * the ONE place a spawn's dotted target is resolved to a tc_sig_t: the
 * spawn-target gate (in the VELO_AST_SPAWN case of check_expr_impl, below)
 * calls it once to decide admissibility and diagnose "unknown"/"private";
 * the fallible-return check and mark_moved_spawn_args (right below) call it
 * again on a target the gate has ALREADY proven resolves, so neither needs
 * to re-derive the module id or repeat the private-name check. Does not
 * itself check velo_ast_name_is_private — the gate does that separately so
 * the "unknown task" and "'x' is private" diagnostics stay distinct,
 * matching the plain dotted CALL arm's own split. */
static const tc_sig_t *
spawn_dotted_task_sig(tc_t *tc, const velo_ast_node_t *tgt)
{
    if (tgt == NULL || tgt->kind != VELO_AST_ATTR) {
        return NULL;
    }
    int mmod = tc_module_base(tc, tgt->a);
    if (mmod < 0) {
        return NULL;
    }
    return module_member_sig(tc, mmod, tgt->text, tgt->text_len);
}

/* a Socket/File value handed to a spawned task's Socket/File
 * parameter is MOVED -- ownership transfers to the child (native: the arg's
 * pool slot is transferred out of the parent's pool so only the child's
 * teardown closes it; VM: the same move, in VELO_OP_SPAWN's arg-binding
 * loop -- Socket and File). The checker
 * is the ONE place both backends' accept/reject boundary is decided, so this
 * runs from the VELO_AST_SPAWN case only, on a plain `spawn task(...)` OR a
 * module-DOTTED `spawn m.task(...)` (resolved through
 * spawn_dotted_task_sig, the same resolver the spawn-target gate itself
 * uses, so the two cannot disagree about which task's parameters this
 * walks). A method/extern-coroutine spawn target is rejected earlier, by the
 * spawn-target gate itself, and never reaches here.
 *
 * Binds the call through velo_ast_bind_call (the SAME resolver check_call
 * itself uses) so that a POSITIONAL and a KEYWORD argument are walked
 * identically, in PARAMETER order -- res->fixed[k] is param k's bound
 * expression whichever spelling supplied it. That is what lets a SECOND
 * Socket/File-typed arg naming an already-moved variable inside this SAME
 * call (`spawn f(conn, conn)` or the keyword-spelled `spawn f(a=conn,
 * b=conn)`) be caught immediately, left-to-right by DECLARED parameter order,
 * without waiting for a later statement's IDENT read (check_expr's own
 * VELO_AST_IDENT arm) to see it.
 *
 * BOTH backends' move is keyed on the PARAMETER's static type
 * alone (vm.c's VELO_OP_SPAWN arm, codegen_async_spawn.c's
 * emit_native_spawn_arg), with no regard for what kind of expression the
 * argument was, or whether it arrived positionally or by keyword -- so a
 * non-IDENT argument would fall through a `continue` UNMARKED and UNCHECKED,
 * and both backends moved it anyway. That is unsound whenever the expression
 * can still be reached through some OTHER live name after the spawn: a struct
 * field
 * (`spawn holder(s.f) inside d`) or a list/dict element
 * (`spawn holder(xs[0]) inside d`) obviously alias `s`/`xs`, which the parent
 * goes on using -- and so, less obviously, can a CALL RESULT: a getter that
 * returns a struct's own handle field (`task pick(h: Holder) -> Socket:
 * return h.s`) hands back the SAME object `h.s` still names, so
 * `spawn holder(pick(h)) inside d` moves it out from under `h` exactly as the
 * field-read shape does (verified live: both backends move it, and `h.s`
 * dangles for whatever runs after the spawn). Nothing here can tell a call
 * that mints a genuinely fresh handle (`accept(l)`, `open(path)!`) apart from
 * one that merely forwards an existing one -- so every non-IDENT shape is
 * refused alike, the same conservative rule a field/index read gets. Binding
 * the result to a name first (`c = pick(h); spawn holder(c) inside d`) is
 * always available and puts the move back under the ordinary IDENT tracking
 * below.
 *
 * The ORIGINAL bug reproduced above is a
 * POSITIONAL argument. A KEYWORD-spelled one must not dodge this function
 * entirely -- a positional-index loop would treat `call->items[i]`'s
 * own AST kind as the test, so a `VELO_AST_KWARG` at position i would be
 * skipped outright regardless of which parameter it actually targets (a keyword
 * argument may name ANY parameter, not the one at its own syntactic
 * position, so a positional index cannot stand in for it). That would reopen
 * the double-move protection: a bare
 * plain-variable keyword argument (`spawn f(conn=s) inside d`) would never get
 * `sym->flow.moved` set either, so `spawn f(conn=s) inside d` twice over the
 * same `s` would register the SAME `velo_lang_socket_t` in two different child
 * pools
 * -- verified live, a double-close/double-free neither backend's checker
 * caught. Native happens to decline every keyword-spelled spawn call outright
 * (`native_spawn_ok`'s positional-only fence, codegen_gate_spawn.c), but that
 * is a NATIVE-LOWERING gate, not a checker rule -- it does nothing for the VM,
 * which accepts and runs a keyword-spelled spawn call today (the language
 * permits keyword arguments in a task call generally). velo_ast_bind_call
 * closes this by construction: it resolves every argument, however spelled,
 * to the DECLARED parameter it fills, so the walk below never has to know
 * which spelling produced `res->fixed[k]`. */
static void mark_moved_spawn_args(tc_t *tc, const velo_ast_node_t *spawn,
                                  const velo_ast_node_t *call);

/* tc_reach_fail's arm for a walk that gave up: @p why is the reason. */
static void
reach_gave_up_fail(tc_t *tc, tc_reach_site_t site, type_t shown,
                   const velo_ast_node_t *at, const char *why)
{
    switch (site) {
    case TC_REACH_SPAWN_RESULT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a spawned task cannot return %s: %s", tn(shown), why);
        break;
    case TC_REACH_CHAN_ELEM:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s cannot be a channel element: %s", tn(shown), why);
        break;
    case TC_REACH_CHAN_FUNC:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s is not supported as a channel element: %s", tn(shown), why);
        break;
    case TC_REACH_AWAIT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "cannot await %s: %s", tn(shown),
                why);
        break;
    case TC_REACH_LAMBDA_CAPTURE:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a lambda cannot capture '%.*s' (%s): %s", (int)at->text_len,
                at->text, tn(shown), why);
        break;
    case TC_REACH_COPY:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s has no .copy(): %s",
                tn(shown), why);
        break;
    case TC_REACH_CROSS:
        break; /* reported by tc_cross_fail */
    }
}

/* @ref tc_reach_fail (typecheck_internal.h). */
void
tc_reach_fail(tc_t *tc, tc_reach_site_t site, type_t shown,
              const velo_ast_node_t *at)
{
    char any[256];
    if (tc_reach_gave_up(tc, any, sizeof any)) {
        reach_gave_up_fail(tc, site, shown, at, any);
        return;
    }
    switch (site) {
    case TC_REACH_SPAWN_RESULT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a spawned task cannot return %s: an instance of "
                "it holds a channel or TlsConn -- return a concrete type",
                tn(shown));
        break;
    case TC_REACH_CHAN_ELEM:
        /* A session is freed with the Socket it rides when the task owning
         * that Socket ends, so a receiver could be left holding a freed
         * session. A TlsConn reaches another task only as a spawn ARGUMENT
         * (the spawner outlives the child). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s cannot be a channel element: a TlsConn is freed with its "
                "Socket when the task owning that Socket ends (gitea #489) -- "
                "pass it to a spawned task as an argument instead",
                tn(shown));
        break;
    case TC_REACH_CHAN_FUNC:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s is not supported as a channel element: it holds a "
                "function value, which does not cross a channel (gitea "
                "#567 DEC-567-4)",
                tn(shown));
        break;
    case TC_REACH_AWAIT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "cannot await %s: its channel dies with the minting task "
                "(docs/channel-lifetime.md)",
                tn(shown));
        break;
    case TC_REACH_LAMBDA_CAPTURE:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a lambda cannot capture '%.*s' (%s): an instance of it "
                "holds a Socket, File, Chan, Future or TlsConn, which a "
                "function value's copy cannot carry -- capture a concrete "
                "type",
                (int)at->text_len, at->text, tn(shown));
        break;
    case TC_REACH_COPY:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s has no .copy(): an instance of it holds a @%s struct, "
                "whose state two values may not share -- make another",
                tn(shown), VELO_LANG_META_NOCOPY);
        break;
    case TC_REACH_CROSS:
        break; /* reported by tc_cross_fail */
    }
}

/* a spawned task's RESULT may not carry a Chan
 * (checked first, below) or a TlsConn, nor be a future (the VM faults the
 * child at its finish; the other result REFUSE cells are the AWAIT's).
 *
 * TlsConn: a spawned task's RESULT may not carry one. A session is
 * freed with the Socket it rides when the task owning that Socket ends, and a
 * session the child minted rides a Socket that is the child's (a Socket the
 * child was GIVEN stayed with the spawner, velo_lang_socket_spawn_move) --
 * so the awaiter would be handed a freed session. Return the Socket and
 * begin the session in the awaiting task, or keep the work in the child.
 * A SYNC call returning one is fine: it shares or borrows its caller's
 * pools. False after reporting. */
static bool
spawn_result_ok(tc_t *tc, type_t ret, const velo_ast_node_t *at)
{
    bool open = false;
    char any[256];
    if (tc_type_reaches_chan(tc, ret, &open)) {
        if (tc_reach_gave_up(tc, any, sizeof any)) {
            reach_gave_up_fail(tc, TC_REACH_SPAWN_RESULT, ret, at, any);
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                tc_type_reaches_shared(tc, ret)
                    ? "a spawned task cannot return %s: it carries a shared "
                      "collection, which dies with its "
                      "minting task -- mint it in the awaiting task and pass "
                      "it in"
                    : "a spawned task cannot return %s: it carries a "
                      "channel, which dies with its minting task "
                      "(docs/channel-lifetime.md)",
                tn(ret));
        return false;
    }
    if (tc_type_reaches_tls_conn(tc, ret, &open)) {
        if (tc_reach_gave_up(tc, any, sizeof any)) {
            reach_gave_up_fail(tc, TC_REACH_SPAWN_RESULT, ret, at, any);
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a spawned task cannot return %s: a TlsConn dies with its "
                "Socket's task (gitea #489) -- call without `spawn`, or "
                "return the Socket",
                tn(ret));
        return false;
    }
    /* A FUTURE result (the E5 FUTURE
     * cell REFUSES) is refused HERE, at the spawn, because the VM faults
     * the child at its own finish ("returning a future is not supported",
     * error 1304) whether or not anyone awaits it. Every other REFUSE cell
     * of the result edge -- a File, or a File / Socket / Chan / future
     * member at any depth -- is refused where the value CROSSES, the AWAIT
     * and the select CASE (tc_type_cross_refused there): a bare or
     * never-awaited spawn of such a task runs correctly on both backends
     * (the result is never copied out), so refusing the spawn would reject
     * a working program. */
    if (ret.kind == TY_FUTURE) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a spawned task cannot return %s: %s", tn(ret),
                tc_cross_refuse_why(ret, VELO_LANG_CROSS_AWAIT_RESULT));
        return false;
    }
    if (open) {
        tc_defer_reach(tc, TC_REACH_SPAWN_RESULT, ret, ret, at);
    }
    return true;
}

/* A plain word or string: no object a Socket could ride. */
static bool
lend_plain_kind(ty_kind_t k)
{
    return k == TY_INT || k == TY_FLOAT || k == TY_BOOL || k == TY_STRING ||
           k == TY_ENUM || k == TY_CHAR || k == TY_NONE || k == TY_BYTES;
}

/* Does the call @p c keep nothing of a Socket it is given, once it returns?
 * A builtin, or a velo task with no `mut` parameter whose result can hold no
 * handle (tc_type_holds_no_handle; an error union's ok half included). A
 * local callable, a method or a task returning anything else may hand the
 * Socket back or store it. */
static bool
lend_call_keeps_nothing(tc_t *tc, const velo_ast_node_t *c)
{
    const velo_ast_node_t *callee = c->a;
    const tc_sig_t *sig = NULL;
    if (callee != NULL && callee->kind == VELO_AST_IDENT) {
        if (sym_find(tc, callee->text, callee->text_len) != NULL) {
            return false;
        }
        sig = sig_lookup(tc, callee->text, callee->text_len);
        if (sig == NULL) {
            return true; /* a builtin: none returns a Socket it was given */
        }
    } else if (callee != NULL && callee->kind == VELO_AST_ATTR) {
        int mmod = tc_module_base(tc, callee->a);
        if (mmod < 0) {
            return false;
        }
        sig = module_member_sig(tc, mmod, callee->text, callee->text_len);
    }
    if (sig == NULL || sig->mut_params != 0) {
        return false;
    }
    type_t r = sig->ret;
    if (r.kind == TY_ERRUNION && r.elem != NULL) {
        r = *r.elem;
    }
    return tc_type_holds_no_handle(tc, r);
}

/* Is @p n, met in a body walk with ancestors @p up (parent first), a
 * direct argument of a call that keeps nothing, or of a spawn? */
static bool
lend_arg_keeps_nothing(tc_t *tc, const velo_ast_node_t *n,
                       const velo_ast_node_t *const up[3])
{
    const velo_ast_node_t *c = up[0];
    const velo_ast_node_t *above = up[1];
    if (c != NULL && c->kind == VELO_AST_KWARG) {
        c = up[1];
        above = up[2];
    }
    if (c == NULL || c->kind != VELO_AST_CALL || c->a == n || c->a == up[0]) {
        return false;
    }
    return (above != NULL && above->kind == VELO_AST_SPAWN && above->a == c) ||
           lend_call_keeps_nothing(tc, c);
}

/* What lend_walk finds in a task body. */
typedef struct {
    const velo_ast_node_t *escape; /* a use that may alias the lent field */
    bool spawn_in_comprehension;   /* the lending spawn is in one */
} lend_walk_t;

/* One walk of @p body for the lend of @p lent (`base.field`) by @p spawn:
 * - an ESCAPE: a read of `base.field` other than @p lent, or `base` passed
 *   whole, that is not a direct argument of a spawn or of a call that keeps
 *   nothing, or a method called on `base` (it may hand the field back).
 *   Syntactic over the whole body, so an alias made after the block is
 *   refused too (conservative);
 * - whether @p spawn sits in a comprehension, which may run it again.
 * An OOM reports the body itself as the escape (refuse, never admit). */
static lend_walk_t
lend_walk(tc_t *tc, const velo_ast_node_t *body, const velo_ast_node_t *base,
          const velo_ast_node_t *lent, const velo_ast_node_t *spawn)
{
    typedef struct {
        const velo_ast_node_t *n;
        const velo_ast_node_t *up[3]; /* parent, grandparent, great- */
        bool in_comp;
    } frame_t;
    lend_walk_t out = {NULL, false};
    size_t cap = 64;
    size_t top = 0;
    frame_t *st = malloc(cap * sizeof *st);
    if (st == NULL) {
        out.escape = body;
        return out;
    }
    st[top++] = (frame_t){body, {NULL, NULL, NULL}, false};
    while (top > 0 && out.escape == NULL) {
        frame_t f = st[--top];
        const velo_ast_node_t *n = f.n;
        if (n == spawn) {
            out.spawn_in_comprehension = f.in_comp;
        }
        bool names_base = n->kind == VELO_AST_IDENT &&
                          n->text_len == base->text_len &&
                          memcmp(n->text, base->text, base->text_len) == 0;
        const velo_ast_node_t *par = f.up[0];
        if (names_base && par != NULL && par->kind == VELO_AST_ATTR &&
            par->a == n) {
            /* `base.x`: judged at the ATTR, as a field read or a callee. */
        } else if (names_base && !lend_arg_keeps_nothing(tc, n, f.up)) {
            const velo_ast_node_t *c = par;
            if (c != NULL && c->kind == VELO_AST_KWARG) {
                c = f.up[1];
            }
            if (c != NULL && c->kind == VELO_AST_CALL) {
                out.escape = n; /* passed whole to a call that may keep */
                break;
            }
        }
        if (n->kind == VELO_AST_ATTR && n != lent && n->a != NULL &&
            n->a->kind == VELO_AST_IDENT && n->a->text_len == base->text_len &&
            memcmp(n->a->text, base->text, base->text_len) == 0) {
            bool callee =
                par != NULL && par->kind == VELO_AST_CALL && par->a == n;
            bool same = n->text_len == lent->text_len &&
                        memcmp(n->text, lent->text, lent->text_len) == 0;
            if (callee || (same && !lend_arg_keeps_nothing(tc, n, f.up))) {
                out.escape = n;
                break;
            }
        }
        const velo_ast_node_t *kids[3] = {n->a, n->b, n->c};
        size_t need = top + 3 + n->items.count;
        if (need > cap) {
            while (cap < need) {
                cap *= 2;
            }
            frame_t *grown = realloc(st, cap * sizeof *st);
            if (grown == NULL) {
                out.escape = body;
                break;
            }
            st = grown;
        }
        frame_t child = {NULL,
                         {n, f.up[0], f.up[1]},
                         f.in_comp || n->kind == VELO_AST_COMPREHENSION};
        for (size_t i = 0; i < 3; i++) {
            if (kids[i] != NULL) {
                child.n = kids[i];
                st[top++] = child;
            }
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (n->items.items[i] != NULL) {
                child.n = n->items.items[i];
                st[top++] = child;
            }
        }
    }
    free(st);
    return out;
}

/* velo_ast_visit callbacks for lend_defer_names: @p ctx is the root IDENT
 * a defer body must not name. */
static velo_ast_visit_t
lend_names_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *base = ctx;
    return n->kind == VELO_AST_IDENT && n->text_len == base->text_len &&
                   memcmp(n->text, base->text, base->text_len) == 0
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
lend_defer_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->kind != VELO_AST_DEFER) {
        return VELO_AST_VISIT_DESCEND;
    }
    return velo_ast_visit(n->b, lend_names_visit, ctx) ? VELO_AST_VISIT_STOP
                                                       : VELO_AST_VISIT_SKIP;
}

/* Does a `defer` / `errdefer` in the Domain body @p body name @p base? It
 * runs before the block's join, so it would use the stream while the
 * borrower may still hold it. */
static bool
lend_defer_names(const velo_ast_node_t *body, const velo_ast_node_t *base)
{
    return body != NULL && velo_ast_visit(body, lend_defer_visit, (void *)base);
}

/* A type no Socket can ride: a word, a str, an enum, or a List / Set /
 * Dict of those. */
static bool
lend_type_handle_free(const type_t *t)
{
    if (lend_plain_kind(t->kind)) {
        return true;
    }
    if (t->kind != TY_LIST && t->kind != TY_SET && t->kind != TY_DICT) {
        return false;
    }
    return t->elem != NULL && lend_plain_kind(t->elem->kind) &&
           (t->kind != TY_DICT ||
            (t->key != NULL && lend_plain_kind(t->key->kind)));
}

/* True unless @p s is a parameter (or `self`) of the body being checked
 * and another parameter may hold a Socket: a caller may pass one Socket
 * in both (`h.lend(h.a)`), and a parameter's ownership proof does not
 * exclude that. Parameters are the body's first symbols. */
static bool
lend_params_exclusive(tc_t *tc, const sym_t *s)
{
    int nparams = 0;
    for (size_t i = 0; i < tc->cur_body->items.count; i++) {
        const velo_ast_node_t *p = tc->cur_body->items.items[i];
        nparams += p != NULL && p->kind == VELO_AST_PARAM;
    }
    int si = (int)(s - tc->syms);
    if (si >= nparams) {
        return true;
    }
    for (int i = 0; i < nparams && i < tc->nsyms; i++) {
        if (i != si && !lend_type_handle_free(&tc->syms[i].flow.ty)) {
            return false;
        }
    }
    return true;
}

/* DEC-1573-1 (b): a Socket FIELD argument `spawn f(p.f) inside d` is LENT,
 * not moved: the Socket stays in the spawner's pool and the child shares it
 * until the Domain block's join, which every exit edge of the block runs.
 * Admitted only when `p` is a local bound before that `with Domain() as d`
 * (the innermost one: the spawn arm has already refused any other name) and
 * the spawn is in no loop inside the block (a second pass would lend the
 * same stream again); until the block ends, `p` may be used only to read a
 * field it does not lend (sym_flow_t.lent, tc_lend_use_blocked). Stamps
 * `spawn_borrow` on @p arg for both backends. False after reporting. */
static bool
lend_spawn_field(tc_t *tc, const velo_ast_node_t *spawn,
                 const velo_ast_node_t *arg)
{
    const velo_ast_node_t *base = arg->a;
    sym_t *s = base != NULL && base->kind == VELO_AST_IDENT
                   ? sym_find(tc, base->text, base->text_len)
                   : NULL;
    if (s == NULL || s->flow.ty.kind != TY_STRUCT || s->flow.ty.sdecl == NULL ||
        tc->n_domains == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "a Socket spawn argument must be a plain variable, or a "
                "field of a local struct the task borrows inside its "
                "`with Domain()` block (`spawn f(p.stdout) inside d`)");
        return false;
    }
    const struct tc_domain_scope *top = &tc->domains[tc->n_domains - 1];
    int fi = field_index(s->flow.ty.sdecl, arg->text, arg->text_len);
    if (s - tc->syms >= top->nsyms) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' can be lent to a spawned task only when '%.*s' "
                "is bound before its `with Domain()` block",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text,
                (int)base->text_len, base->text);
        return false;
    }
    if (!s->flow.owns_handle || s->flow.shared || s->flow.members_shared) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent to a spawned task: another name "
                "may reach '%.*s' or its Socket, and the parent could use "
                "the stream through it while the task holds it (bind it "
                "straight from a task whose parameters hold no handle, or "
                "take it as a parameter)",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text,
                (int)base->text_len, base->text);
        return false;
    }
    if (tc->cur_body == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' can be lent to a spawned task only in a task or "
                "method body",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text);
        return false;
    }
    lend_walk_t w = lend_walk(tc, tc->cur_body->b, base, arg, spawn);
    if (w.escape != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent to a spawned task: line %u "
                "may keep it under another name (only a call that keeps "
                "nothing, or a spawn, may take it or '%.*s' as an argument)",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text,
                w.escape->line, (int)base->text_len, base->text);
        return false;
    }
    if (w.spawn_in_comprehension) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent in a comprehension: every "
                "element would lend it again",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text);
        return false;
    }
    if (!lend_params_exclusive(tc, s)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent to a spawned task: '%.*s' is a "
                "parameter, and another parameter may hold the same Socket",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text,
                (int)base->text_len, base->text);
        return false;
    }
    if (lend_defer_names(top->body, base)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent to a spawned task: a `defer` in "
                "its `with Domain()` block names '%.*s', and it runs before "
                "the block's join",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text,
                (int)base->text_len, base->text);
        return false;
    }
    if (tc->n_loops > top->n_loops) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent in a loop inside its `with "
                "Domain()` block: every pass would lend it again (open the "
                "Domain inside the loop instead)",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text);
        return false;
    }
    if (s->flow.lent != 0 && s->flow.lent_depth != top->body_depth) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s' already lends a field to a task of an enclosing "
                "Domain block (line %u): lend its fields from one Domain",
                (int)base->text_len, base->text, s->flow.lent_line);
        return false;
    }
    if (fi < 0 || fi >= 32) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'%.*s.%.*s' cannot be lent: only a struct's first 32 "
                "members can be",
                (int)base->text_len, base->text, (int)arg->text_len, arg->text);
        return false;
    }
    if (s->flow.lent == 0) {
        s->flow.lent_depth = top->body_depth;
        s->flow.lent_line = spawn->line;
    }
    s->flow.lent |= UINT32_C(1) << fi;
    ((velo_ast_node_t *)arg)->spawn_borrow = true;
    return true;
}

static void
mark_moved_spawn_args(tc_t *tc, const velo_ast_node_t *spawn,
                      const velo_ast_node_t *call)
{
    if (call == NULL || call->a == NULL ||
        (call->a->kind != VELO_AST_IDENT && call->a->kind != VELO_AST_ATTR)) {
        return;
    }
    const tc_sig_t *s = call->a->kind == VELO_AST_IDENT
                            ? sig_lookup(tc, call->a->text, call->a->text_len)
                            : spawn_dotted_task_sig(tc, call->a);
    if (s == NULL) {
        return;
    }
    velo_bind_result_t *res = tc_bindres_push(tc);
    if (res == NULL) {
        return; /* OOM: check_call already reported it for this same call. */
    }
    char errbuf[128];
    const velo_ast_node_t *at = call;
    if (velo_ast_bind_call(call, s->decl, 0, TC_MAX_PARAMS, res, errbuf,
                           sizeof errbuf, &at) < 0) {
        /* check_call already bound and validated this call before either
         * caller below reaches mark_moved_spawn_args, so a bind failure here
         * is unreachable on the normal (checker-driven) path -- nothing to
         * mark. */
        tc_bindres_pop(tc);
        return;
    }
    for (size_t i = 0; i < (size_t)res->nfixed && (int)i < s->nparams; i++) {
        const velo_ast_node_t *arg = res->fixed[i];
        if (arg == NULL) {
            continue; /* an Out[T] param: nothing supplied to move (spawn
                        callees are never @extern, so unreachable here). */
        }
        ty_kind_t pk = s->params[i].kind;
        /* which parameters MOVE is the crossing table's E1
         * cell (crossing.c) — the one the VM's spawn snapshot and the
         * native spawn gate read too. A cell whose proof is CHECKER_MOVE
         * names this walk as the owner of that proof (today: Socket, File).
         * E1 has no REFUSE cell for the value itself (crossing.c says why;
         * the member column's refusal is asked in check_task_sig_call, on
         * the instantiated parameter types), so every other
         * answer needs nothing from the checker. */
        if (velo_lang_crossing(VELO_LANG_CROSS_SPAWN_ARG,
                               tc_cross_row_of(s->params[i]))
                .req != VELO_LANG_CROSS_REQ_CHECKER_MOVE) {
            continue;
        }
        if (arg->kind == VELO_AST_ATTR && pk == TY_SOCKET) {
            if (!lend_spawn_field(tc, spawn, arg)) {
                tc_bindres_pop(tc);
                return;
            }
            continue;
        }
        if (arg->kind != VELO_AST_IDENT) {
            /* Not a plain variable: both backends move it regardless (see
             * this function's own doc), and a struct field, an index, or a
             * call result may still be reachable through another live name
             * after the spawn -- refuse it here rather than let it move
             * silently. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                    "%s spawn argument must be a plain variable — bind it "
                    "to a local first, then spawn with that name (a struct "
                    "field, an index, or a call result may still be "
                    "reachable through another alias, and the spawn moves "
                    "the handle out from under it)",
                    tc_a(kind_name(pk)));
            tc_bindres_pop(tc);
            return;
        }
        sym_t *sym = sym_find(tc, arg->text, arg->text_len);
        if (sym == NULL) {
            continue;
        }
        if (sym->flow.moved) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                    "'%.*s' was moved into a spawned task at line %u and "
                    "cannot be used again here (bind it again before use)",
                    (int)arg->text_len, arg->text, sym->flow.moved_line);
            tc_bindres_pop(tc);
            return;
        }
        if (!sym->flow.owns_handle) {
            /* the move would take the handle out from under
             * another name that still reaches it (the result of a velo call
             * that may return its argument, a field, an element, another
             * local) — sym_t.flow.owns_handle's doc. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                    "'%.*s' may share its %s with another name, so a spawn "
                    "cannot move it (bind it straight from accept/connect/"
                    "listen/open/stdin or from a task whose parameters are "
                    "all scalars, strs or enums, or lists, sets and dicts of "
                    "them, or take it as a parameter)",
                    (int)arg->text_len, arg->text, kind_name(pk));
            tc_bindres_pop(tc);
            return;
        }
        sym->flow.moved = true;
        sym->flow.moved_line = spawn->line;
    }
    tc_bindres_pop(tc);
}

/* Is @p sl a slice of the parser's destructuring temporary (the value of a
 * starred target, parser_stmt.c's unpack_star_slice)? */
static bool
slices_unpack_temp(const velo_ast_node_t *sl)
{
    const velo_ast_node_t *b = sl->a;
    return b != NULL && b->kind == VELO_AST_IDENT && b->text != NULL &&
           b->text_len >= VELO_MANGLE_UNPACK_TEMP_LEN &&
           memcmp(b->text, VELO_MANGLE_UNPACK_TEMP,
                  VELO_MANGLE_UNPACK_TEMP_LEN) == 0;
}

void
tc_arm_checked_arg(tc_t *tc, const velo_ast_node_t *arg, type_t t)
{
    /* Grown, never capped: every level of a nesting holds its consumed
     * entries until its call returns, so a fixed stack would run out at
     * some depth and silently walk twice again from there. On OOM the
     * argument is merely walked again. */
    if (tc->narmed == tc->armed_cap) {
        size_t cap = tc->armed_cap != 0 ? 2 * tc->armed_cap : 32;
        tc_armed_arg_t *grown = realloc(tc->armed, cap * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        tc->armed = grown;
        tc->armed_cap = cap;
    }
    tc->armed[tc->narmed].node = arg;
    tc->armed[tc->narmed].type = t;
    tc->narmed++;
}

type_t
tc_check_arg_once(tc_t *tc, const velo_ast_node_t *arg)
{
    type_t t = check_expr(tc, arg);
    tc_arm_checked_arg(tc, arg, t);
    return t;
}

bool
tc_take_checked_arg(tc_t *tc, const velo_ast_node_t *node, type_t *out)
{
    for (size_t i = tc->narmed; i-- > 0;) {
        if (tc->armed[i].node == node) {
            tc->armed[i].node = NULL;
            *out = tc->armed[i].type;
            return true;
        }
    }
    return false;
}

bool
tc_is_armed(const tc_t *tc, const velo_ast_node_t *node)
{
    for (size_t i = tc->narmed; i-- > 0;) {
        if (tc->armed[i].node == node) {
            return true;
        }
    }
    return false;
}

/* A bare `__name__` no local, const or task claims: the dotted name of the
 * module it is written in (`gpu.cuda`), `__main__` in the entry module (a
 * library or module unit's stem instead: `program->unit_name`),
 * folded into a str literal so no backend ever sees the name. */
static type_t
fold_module_name(tc_t *tc, velo_ast_node_t *node)
{
    const char *name = "__main__";
    uint32_t len = 8;
    if (tc->cur_mod == 0 && tc->program->unit_name != NULL) {
        name = tc->program->unit_name;
        len = (uint32_t)strlen(name);
    } else if (tc->cur_mod != 0 &&
               !mod_qualifier(tc, tc->cur_mod, &name, &len)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: module %u has no import naming it",
                (unsigned)tc->cur_mod);
        return scalar(TY_ANY);
    }
    char *q = malloc((size_t)len + 2);
    if (q == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    q[0] = '"';
    memcpy(q + 1, name, len);
    q[len + 1] = '"';
    const char *owned =
        velo_ast_own_text((velo_ast_node_t *)tc->program, q, (size_t)len + 2);
    free(q);
    if (owned == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    node->kind = VELO_AST_STRING;
    node->text = owned;
    node->text_len = len + 2;
    return check_expr(tc, node);
}

/* The type of an expression. When type recording is on
 * (velo_lang_typecheck_types), the result is projected onto node->rtype for the
 * C backend; every internal caller goes through this wrapper. (The container /
 * lambda fast paths in check_expr_expected return without going through here,
 * so those nodes are not recorded yet — harmless while they lower to boxed;
 * route them through record_node_type when collections are lowered natively.)
 */
type_t
check_expr(tc_t *tc, const velo_ast_node_t *node)
{
    tc->expr_checks++;
    type_t armed;
    if (tc->narmed != 0 && tc_take_checked_arg(tc, node, &armed)) {
        return armed;
    }
    if (node->kind == VELO_AST_BINARY && node->a != NULL &&
        node->a->kind == VELO_AST_BINARY) {
        /* The whole chain's own post-processing happens inside; the top node
         * is the last of the loop. */
        return check_binary_spine(tc, node);
    }
    if (velo_ast_is_dunder_chain(node)) {
        return check_dunder_call_chain(tc, node);
    }
    if (node->named_decl != NULL &&
        node->named_decl->kind == VELO_AST_CONST_DECL &&
        node->named_decl->mod_id != tc->cur_mod) {
        /* A folded const reference: the value's names (`E` in `E.Y`) belong
         * to the const's module, whichever module re-checks the fold. */
        const uint16_t saved_mod = tc->cur_mod;
        tc->cur_mod = node->named_decl->mod_id;
        const type_t t = check_expr_impl(tc, node);
        check_expr_post(tc, node, t);
        tc->cur_mod = saved_mod;
        return t;
    }
    type_t t = check_expr_impl(tc, node);
    check_expr_post(tc, node, t);
    return t;
}

bool
tc_mod_is_stdlib(const velo_ast_node_t *prog, uint16_t mod)
{
    const char *p = prog != NULL && prog->mod_paths != NULL &&
                            (size_t)mod < prog->nmod_paths
                        ? prog->mod_paths[mod]
                        : NULL;
    size_t n = p != NULL ? strlen(p) : 0;
    return n >= 3 && p[0] == '<' && p[n - 1] == '>' &&
           velo_lang_stdlib_source(p + 1, n - 2) != NULL;
}

/* Is field @p name of @p sdecl `_`-private to a module the code being
 * checked is not (nor that module's `_test.velo` sibling)? The standard
 * library's modules reach one another's private fields (one module builds
 * another's struct, sim's `os.Session(_id=...)`); a user module never does. */
static bool
field_private_here(const tc_t *tc, const velo_ast_node_t *sdecl,
                   const char *name, uint32_t len)
{
    return velo_ast_name_is_private(name, len) &&
           sdecl->mod_id != tc->cur_mod &&
           !velo_ast_private_reaches(tc->program, sdecl->mod_id, tc->cur_mod) &&
           !(tc_mod_is_stdlib(tc->program, sdecl->mod_id) &&
             tc_mod_is_stdlib(tc->program, tc->cur_mod));
}

bool
tc_field_reachable(tc_t *tc, const velo_ast_node_t *at,
                   const velo_ast_node_t *sdecl, const char *name, uint32_t len)
{
    if (at->derived || !field_private_here(tc, sdecl, name, len)) {
        return true; /* a read the checker wrote (ast.h, derived) */
    }
    tc_fail(tc, VELO_ERROR_LANG_NAME, at,
            "field '%.*s' of %s is private to its module (a leading '_')",
            (int)len, name, tn(struct_type(sdecl)));
    return false;
}

bool
tc_method_reachable(tc_t *tc, const velo_ast_node_t *at,
                    const velo_ast_node_t *sdecl, const char *name,
                    uint32_t len)
{
    /* A dunder (`__str__`) is a protocol slot, never a private name. */
    bool dunder = len >= 4 && name[1] == '_' && name[len - 1] == '_' &&
                  name[len - 2] == '_';
    if (dunder || !field_private_here(tc, sdecl, name, len)) {
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_NAME, at,
            "method '%.*s' of %s is private to its module (a leading '_')",
            (int)len, name, tn(struct_type(sdecl)));
    return false;
}

bool
tc_struct_ctor_reachable(tc_t *tc, const velo_ast_node_t *at,
                         const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (field_private_here(tc, sdecl, f->text, f->text_len)) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, at,
                    "cannot construct %s positionally here: its field "
                    "'%.*s' is private to its module (a leading '_')",
                    tn(struct_type(sdecl)), (int)f->text_len, f->text);
            return false;
        }
    }
    return true;
}

/* ATTR expression (obj.field / module-member / dotted-enum / dotted-const),
 * split out of check_expr_impl's giant switch: this ONE
 * case (the biggest, at ~210 lines, ending in a generic struct field's
 * own tvar_binding_t[TC_MAX_PARAMS] table) was the dominant contributor
 * to a frame well over budget -- switch cases share ONE scope in C, so
 * unlike an if-chain's sibling blocks, GCC cannot overlap their locals.
 * Always returns. */
static type_t
check_expr_attr(tc_t *tc, const velo_ast_node_t *node)
{
    const velo_ast_node_t *bnode = node->a;
    /* An enum-member default the keyword-construction rewrite copied to a call
     * site, already resolved in the struct's module: its names are not looked
     * up here (the caller may not see them, or name another enum). */
    if (node->derived && node->aux == VELO_AST_ATTR_ENUM_MEMBER &&
        node->resolved_decl != NULL &&
        node->resolved_decl->kind == VELO_AST_ENUM_DECL) {
        return enum_type(node->resolved_decl);
    }
    /* Dotted module member `math.PI` / `math.sqrt` (base names a module
     * brought in with `import X`, not a local). A CONST folds to its value
     * — the same fold a bare const gets, so no backend sees the ATTR; a
     * task-as-value carries the task's signature and is tagged for the
     * backend to emit its module-qualified name. A CALL `math.sqrt(x)` is
     * handled in check_call, not here. Checked before the enum/reflection
     * cases: a name that is a module cannot also be an enum or a task (the
     * loader's clash rule forbids it), so order is for clarity, not
     * correctness. */
    if (bnode->kind == VELO_AST_IDENT) {
        int mmod = tc_module_base(tc, bnode);
        if (mmod >= 0) {
            if (velo_ast_name_is_private(node->text, node->text_len) &&
                !velo_ast_private_reaches(tc->program, (uint16_t)mmod,
                                          tc->cur_mod)) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "'%.*s' is private to module '%.*s'",
                        (int)node->text_len, node->text, (int)bnode->text_len,
                        bnode->text);
                return scalar(TY_ANY);
            }
            const velo_ast_node_t *cd =
                module_member_const(tc, mmod, node->text, node->text_len);
            if (cd != NULL) {
                return fold_const_ref(tc, (velo_ast_node_t *)node, cd);
            }
            const tc_sig_t *fsig =
                module_member_sig(tc, mmod, node->text, node->text_len);
            if (fsig != NULL) {
                /* `m.f` as a first-class VALUE — a function value carrying
                 * the module task's signature, tagged so the C backend
                 * emits the module-qualified thunk (the same tag a dotted
                 * CALL's callee gets; the backend distinguishes value from
                 * call by position). A CALL `m.f(x)` is handled in
                 * check_call and never reaches here. */
                if (fsig->decl != NULL &&
                    velo_ast_decl_is_generic(fsig->decl)) {
                    /* A generic module task has no concrete instantiation
                     * to bind a specialization to — same as the flat
                     * task-as-value, reject rather than close over the base
                     * specialization. */
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "generic module function '%.*s.%.*s' cannot be "
                            "used as a value; a function value must have a "
                            "concrete type (call it, or wrap it in a "
                            "non-generic task)",
                            (int)bnode->text_len, bnode->text,
                            (int)node->text_len, node->text);
                    return scalar(TY_ANY);
                }
                /* an imported module can reach the entry
                 * through an import cycle (`import app` then `app.main`;
                 * the main file keeps mod_id 0) -- the dotted twin of the
                 * flat value arm's refusal. */
                if (tc_reject_entry_main_use(tc, node, fsig->decl,
                                             "used as a value")) {
                    return scalar(TY_ANY);
                }
                if (tc_reject_bodyless_task_value(tc, node, fsig->decl)) {
                    return scalar(TY_ANY);
                }
                if (tc_reject_generator_value(tc, node, fsig->decl)) {
                    return scalar(TY_ANY);
                }
                if (tc->types != NULL) {
                    ((velo_ast_node_t *)node)->aux =
                        VELO_AST_ATTR_MODULE_MEMBER;
                }
                /* the dotted twin of the flat bare-task-value
                 * stamp above — module_value_task_decl reads this instead
                 * of re-deriving the module member by name. */
                record_resolved_decl(tc, node, fsig->decl);
                return (type_t){.kind = TY_FUNC, .sig = fsig};
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "module '%.*s' has no '%.*s'", (int)bnode->text_len,
                    bnode->text, (int)node->text_len, node->text);
            return scalar(TY_ANY);
        }
    }
    /* Dotted enum member `shapes.Dir.NORTH`: a DOUBLE dot —
     * the base is itself `module.Enum` (a nested ATTR resolving to a module
     * enum), and the attribute is the member. Tag the outer ATTR as an enum
     * member; the backend resolves the enum through the module because the
     * base is an ATTR, not an IDENT. */
    if (bnode->kind == VELO_AST_ATTR) {
        int emod = tc_module_base(tc, bnode->a);
        if (emod >= 0) {
            if (velo_ast_name_is_private(bnode->text, bnode->text_len) &&
                !velo_ast_private_reaches(tc->program, (uint16_t)emod,
                                          tc->cur_mod)) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "'%.*s' is private to module '%.*s'",
                        (int)bnode->text_len, bnode->text,
                        (int)bnode->a->text_len, bnode->a->text);
                return scalar(TY_ANY);
            }
            const velo_ast_node_t *edecl =
                module_member_enum(tc, emod, bnode->text, bnode->text_len);
            if (edecl == NULL) {
                /* `m.Pos.of` unapplied, or `m.Pos.<anything>` — the dotted
                 * twin of the bare-name guidance below. */
                if (module_member_refine(tc, emod, bnode->text,
                                         bnode->text_len) != NULL) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "'%.*s.%.*s' is a refinement type, not a "
                            "value — its one constructor is "
                            "'%.*s.%.*s.of(v)', which must be called",
                            (int)bnode->a->text_len, bnode->a->text,
                            (int)bnode->text_len, bnode->text,
                            (int)bnode->a->text_len, bnode->a->text,
                            (int)bnode->text_len, bnode->text);
                    return scalar(TY_ANY);
                }
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "module '%.*s' has no enum '%.*s'",
                        (int)bnode->a->text_len, bnode->a->text,
                        (int)bnode->text_len, bnode->text);
                return scalar(TY_ANY);
            }
            if (enum_member_lookup(edecl, node->text, node->text_len) == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "enum '%.*s' has no member '%.*s'",
                        (int)bnode->text_len, bnode->text, (int)node->text_len,
                        node->text);
                return scalar(TY_ANY);
            }
            if (tc->types != NULL) {
                ((velo_ast_node_t *)node)->aux = VELO_AST_ATTR_ENUM_MEMBER;
            }
            record_resolved_decl(tc, node, edecl);
            return enum_type(edecl);
        }
    }
    /* Enum member `Color.RED`: the base is an enum's name (not a local),
     * the attribute a member; folds to the member's int, typed as the enum.
     */
    if (bnode->kind == VELO_AST_IDENT &&
        sym_find(tc, bnode->text, bnode->text_len) == NULL) {
        const velo_ast_node_t *edecl =
            enum_lookup(tc, bnode->text, bnode->text_len);
        if (edecl != NULL) {
            if (enum_member_lookup(edecl, node->text, node->text_len) == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "enum '%.*s' has no member '%.*s'",
                        (int)bnode->text_len, bnode->text, (int)node->text_len,
                        node->text);
                return scalar(TY_ANY);
            }
            /* Tag the ATTR as an enum member so the C backend folds it to
             * the C enum constant (the enum + member names come off the
             * node). Recording check only; the enum itself rides
             * resolved_decl, which the VM folds from. */
            if (tc->types != NULL) {
                ((velo_ast_node_t *)node)->aux = VELO_AST_ATTR_ENUM_MEMBER;
            }
            record_resolved_decl(tc, node, edecl);
            return enum_type(edecl);
        }
    }
    /* A REFINEMENT TYPE IS NOT A VALUE. `Pos.of(v)`
     * is a CALL and is resolved in check_call; anything else reaching an
     * attribute over a refinement's name — `Pos.of` unapplied, `Pos.x` —
     * would otherwise report "unbound name 'Pos'", which says nothing
     * about the only thing the name can do here. */
    if (bnode->kind == VELO_AST_IDENT &&
        sym_find(tc, bnode->text, bnode->text_len) == NULL) {
        const velo_ast_node_t *rd =
            refine_lookup(tc, bnode->text, bnode->text_len);
        if (rd != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' is a refinement type, not a value — its one "
                    "constructor is '%.*s.of(v)', which must be called",
                    (int)bnode->text_len, bnode->text, (int)bnode->text_len,
                    bnode->text);
            return scalar(TY_ANY);
        }
    }
    /* Reflection (Python-style dunders): `<taskname>.__name__` /
     * `.__doc__` / `.__flags__` — the base is a task's *code name* (an
     * identifier that is not a bound local but names a task) and the field
     * reads its compiled velo_task_info_t. Folds to a constant. */
    if (bnode->kind == VELO_AST_IDENT &&
        sym_find(tc, bnode->text, bnode->text_len) == NULL) {
        const tc_sig_t *rsig = sig_lookup(tc, bnode->text, bnode->text_len);
        if (rsig != NULL) {
            /* stamp the base IDENT the same way the plain
             * bare-task-value arm does (above), so codegen's reflection
             * lowering reads this instead of re-deriving the task by a
             * fresh find_task_by_name(..., n->a->text, ...) scan — the
             * exact "re-resolve by string lookup instead of reading the
             * stamp" gap closed for CALL/IDENT-as-value, extended to
             * this ATTR shape's base. */
            record_resolved_decl(tc, bnode, rsig->decl);
            if (name_eq(node, "__flags__")) {
                annotate(node, VELO_AST_REFLECT_FLAGS);
                return scalar(TY_INT);
            }
            if (name_eq(node, "__name__") || name_eq(node, "__doc__")) {
                annotate(node, name_eq(node, "__name__")
                                   ? VELO_AST_REFLECT_NAME
                                   : VELO_AST_REFLECT_DESCRIPTION);
                return scalar(TY_STRING);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "task '%.*s' has no reflection attribute '%.*s' "
                    "(__name__/__doc__/__flags__)",
                    (int)bnode->text_len, bnode->text, (int)node->text_len,
                    node->text);
            return scalar(TY_ANY);
        }
    }
    type_t base = check_expr(tc, node->a);
    if (base.kind == TY_ENUM && base.sdecl != NULL &&
        enum_name_value_attr(base.sdecl, node)) {
        return check_enum_name_value(tc, (velo_ast_node_t *)node, base.sdecl);
    }
    /* Needs a statically-known struct. A struct reached through a list
     * element has kind TY_STRUCT but a NULL sdecl (element types track only
     * the kind), so its fields are not resolvable yet — reject rather than
     * deref NULL. (This also makes a list-of-structs inert across a task
     * boundary, so its pooled structs can't be shared/mutated.) */
    if (base.kind != TY_STRUCT || base.sdecl == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "field access requires a struct, got %s", tn(base));
        return scalar(TY_ANY);
    }
    int idx = field_index(base.sdecl, node->text, node->text_len);
    if (idx < 0 && method_is_property(
                       method_lookup(base.sdecl, node->text, node->text_len))) {
        return check_property_read(tc, (velo_ast_node_t *)node, base);
    }
    if (idx < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s has no field '%.*s'",
                tn(base), (int)node->text_len, node->text);
        return scalar(TY_ANY);
    }
    if (!tc_field_reachable(tc, node, base.sdecl, node->text, node->text_len)) {
        return scalar(TY_ANY);
    }
    annotate(node, idx); /* the backends read fields by this index */
    /* The field type is resolved with the struct's type params in scope,
     * then its type variables are substituted with this instance's type
     * arguments (a `Box[int]`'s `value: T` field reads as int). */
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = base.sdecl->c;
    type_t ft = tc_field_type(tc, base.sdecl->items.items[idx]);
    tc->tparam_scope = saved;
    /* b comes from tc's binding-scratch pool -- see
     * tc_bindings_push's doc comment. */
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    int nb = struct_instance_bindings(&base, b);
    type_t rt = subst(tc, ft, b, nb);
    tc_bindings_pop(tc);
    return tc_read_field(tc, node, idx, rt);
}

/* INDEX expression (obj[...] / tensor const-generic instantiation /
 * generic-task explicit instantiation), split out of
 * check_expr_impl's giant switch for the same reason as the ATTR case.
 * Always returns. */
static type_t
check_expr_index(tc_t *tc, const velo_ast_node_t *node)
{
    type_t base = check_expr(tc, node->a);
    /* One of the TWO evaluating arms; the other is the assignment target
     * in check_assign_target. Both type the base FIRST, because the
     * refusal is type-directed since T4 — see reject_multi_arg_bracket. */
    if (reject_multi_arg_bracket(tc, node, base)) {
        return scalar(TY_ANY);
    }
    /* A struct that defines `__getitem__` backs subscripting: `obj[i]`
     * dispatches to `obj.__getitem__(i)` (the dunder protocol). */
    const velo_ast_node_t *gi =
        base.kind == TY_STRUCT && base.sdecl != NULL
            ? method_lookup(base.sdecl, "__getitem__", 11)
            : NULL;
    if (gi != NULL) {
        if (tc->quiet) {
            /* Provisional pass must not mutate: return the getitem's
             * declared element type (resolved in the struct's type-param
             * scope, like the method-call path) so a forward-referenced
             * unannotated task returning `obj[i]` still infers — matching
             * native `[]` and the len/contains dunders. TY_ANY only for an
             * unannotated getitem. */
            if (gi->a == NULL) {
                return scalar(TY_ANY);
            }
            const velo_ast_node_t *saved = tc->tparam_scope;
            tc->tparam_scope = base.sdecl->c;
            type_t ret = ty_from_annotation(tc, gi->a);
            tc->tparam_scope = saved;
            tc_callrec_dunder(tc, node, base, gi, node->a, node->b, ret);
            return ret;
        }
        velo_ast_node_t *n = (velo_ast_node_t *)node;
        velo_ast_node_t *recv = n->a; /* obj */
        velo_ast_node_t *arg = n->b;  /* the index */
        n->a = NULL;
        n->b = NULL;
        velo_ast_node_t *gargs[1] = {arg};
        return build_dunder_call(tc, n, recv, gargs, 1, "__getitem__", 11,
                                 &base, NULL);
    }
    /* Constant-index positional projection on a struct with NO
     * `__getitem__` (DEC-66-1/2/4): `p[i]` for a struct-typed
     * base is the field read `p.f(i)` when `i` is a compile-time
     * constant (negative counting from the end, mirroring the
     * heterogeneous tuple's own rule below). There is no INDEX opcode
     * for a struct on either backend — only ATTR — so this arm REWRITES
     * the node into the ATTR field access already lowers; no backend
     * ever sees a positional struct index (CLAUDE.md's "no backend ever
     * sees a meta node" discipline, applied to this rewrite too).
     * `struct_is_extern` excludes BOTH an opaque `@extern` handle (no
     * velo-declared field list at all) and a TRANSPARENT one (a declared
     * field list a plain `.field` access DOES read) — every `@extern`
     * struct declines the PROJECTION unconditionally, the same blanket
     * rule the arithmetic/dunder arms apply to it elsewhere in this
     * file. A VARIABLE index has no static compile-time position (a
     * uniform TUPLE falls back to its one element type when its index is
     * variable; a struct has no such uniform fallback to fall back to)
     * and is an error naming the fix. */
    if (base.kind == TY_STRUCT && base.sdecl != NULL &&
        !struct_is_extern(base.sdecl)) {
        int64_t ci = 0;
        if (!const_int_index(node->b, &ci)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a struct (%s) needs a constant index or a field "
                    "name",
                    tn(base));
            return scalar(TY_ANY);
        }
        size_t nfields = base.sdecl->items.count;
        int64_t pos = ci < 0 ? ci + (int64_t)nfields : ci;
        if (pos < 0 || pos >= (int64_t)nfields) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "struct index %lld is out of range for %s (%zu "
                    "fields)",
                    (long long)ci, tn(base), nfields);
            return scalar(TY_ANY);
        }
        const velo_ast_node_t *field = base.sdecl->items.items[pos];
        if (!tc_field_reachable(tc, node, base.sdecl, field->text,
                                field->text_len)) {
            return scalar(TY_ANY);
        }
        /* Resolved the way a member access resolves it (mirror the
         * plain ATTR arm and the __getitem__ quiet arm above): the
         * struct's type params in scope, then this instance's type
         * arguments substituted in. */
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = base.sdecl->c;
        type_t ft = tc_field_type(tc, field);
        tc->tparam_scope = saved;
        /* b comes from tc's binding-scratch pool. */
        tvar_binding_t *b = tc_bindings_push(tc);
        if (b == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        int nb = struct_instance_bindings(&base, b);
        ft = subst(tc, ft, b, nb);
        tc_bindings_pop(tc);
        if (tc->quiet) {
            /* Provisional pass must not mutate: return the type only. */
            return ft;
        }
        /* Rewrite the INDEX in place into the ATTR field access `p.f(i)`
         * already lowers on both backends. The discarded index literal
         * is handed to the PROGRAM's owned-node pool (freed with the
         * tree) rather than `velo_ast_free`d here directly — this arm
         * never passes it to `check_expr`, so nothing could hold a
         * recorded type keyed on its identity the way the tuple's own
         * constant-index arm's `idx` would, but ownership is still the
         * program's once it is cut out of the tree, matching the
         * established idiom for a detached, still-live subtree. */
        velo_ast_node_t *n = (velo_ast_node_t *)node;
        if (!velo_ast_own((velo_ast_node_t *)tc->program, n->b)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        n->kind = VELO_AST_ATTR;
        n->text = field->text;
        n->text_len = field->text_len;
        n->b = NULL;
        annotate(n, (int32_t)pos); /* the backends read fields by index */
        return ft;
    }
    type_t idx = check_expr(tc, node->b);
    if (tc_kind_is_shared(base.kind)) {
        return tc_shared_index(tc, node, base, idx);
    }
    if (base.kind == TY_SERVED_DICT && !tc->failed) {
        return tc_served_index(tc, node, base, idx);
    }
    if (base.kind == TY_DICT) {
        /* d[k] -> the value type; the key must be compatible. */
        if (base.key != NULL && !assignable(idx, deref_or_any(base.key))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "dict key expects %s, got %s", tn(deref_or_any(base.key)),
                    tn(idx));
        }
        return deref_or_any(base.elem);
    }
    if (base.kind == TY_ARRAY) {
        /* `a[i]` / `t[i, j]` WIDENS the stored element to velo's compute
         * scalar (dtype.h's contract). The index rule is the list's,
         * including counting from the end, applied per axis. */
        for (size_t k = 0; k < index_arity(node); k++) {
            type_t ik = k == 0 ? idx : check_expr(tc, index_arg(node, k));
            if (!is_int_like(ik.kind)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "an index must be an integer, got %s", tn(ik));
                return array_elem_type(base);
            }
        }
        bool row_view = false;
        if (!tensor_static_index_ok(tc, base, node, node, &row_view)) {
            return array_elem_type(base);
        }
        /* A PARTIAL INDEX IS A VIEW (classifier C6): `k`
         * indices on a rank-n tensor, k < n, names a position on the
         * LEADING axes and yields a view of rank n - k over the axes that
         * remain. The extents of those axes are inherited exactly, so
         * `x[i]` on a `Tensor[F32, [3, 2]]` is an `Array[F32, 2]` and
         * `len(x[0])` reads axis 1 — which is how the classifier dream
         * reads a non-zero extent at all (docs/classifier-app-design.md
         * D4). ONE rule at every rank rather than a row special case;
         * `velo_lang_array_row` / `velo_cgarray_row` are its two runtime
         * halves and both compute the offset with `velo_tensor_offset`,
         * the element accessor's own function. */
        if (row_view) {
            return tensor_view_drop_axes(base, index_arity(node));
        }
        return array_elem_type(base);
    }
    if (base.kind != TY_ANY && base.kind != TY_LIST && base.kind != TY_TUPLE &&
        base.kind != TY_STRING && base.kind != TY_BYTES &&
        base.kind != TY_RANGE) {
        char hbuf[160];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "indexing requires an Array, list, tuple, range, string, "
                "bytes, or dict, got %s%s",
                tn(base),
                tc_optional_hint_if(base, node->a, hbuf, sizeof hbuf));
    }
    /* An index must be an integer (bool is int; a float is rejected here,
     * matching the runtime — both backends require an int index). */
    if (!is_int_like(idx.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "an index must be an integer, got %s", tn(idx));
    }
    /* Indexing a string yields a 1-character string; a range yields an int;
     * a list yields its element type. */
    if (base.kind == TY_STRING) {
        return scalar(TY_STRING);
    }
    /* `b[i]` is the byte as an INT 0..255 (design §4.2) —
     * the one index site whose result type differs from its str twin's;
     * the bounds rule (negative from the end, out of range FAULTS `index
     * out of range`) is str's, on both backends. */
    if (base.kind == TY_BYTES) {
        return scalar(TY_INT);
    }
    if (base.kind == TY_RANGE) {
        return scalar(TY_INT);
    }
    if (base.kind == TY_TUPLE && base.elems != NULL) {
        /* A constant index has a static position, so it gets that
         * position's type — bounds-checked at compile time (the arity is
         * part of the type). A variable index has no position: fine on a
         * UNIFORM tuple (every position agrees), an error on a
         * heterogeneous one. */
        int64_t ci = 0;
        if (const_int_index(node->b, &ci)) {
            int64_t pos = ci < 0 ? ci + (int64_t)base.nelems : ci;
            if (pos < 0 || pos >= (int64_t)base.nelems) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "tuple index %lld is out of range for %s",
                        (long long)ci, tn(base));
                return scalar(TY_ANY);
            }
            return deref_or_any(base.elems[pos]);
        }
        if (base.elem == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a heterogeneous tuple (%s) needs a constant index — "
                    "its positions have different types",
                    tn(base));
            return scalar(TY_ANY);
        }
        return deref_or_any(base.elem);
    }
    return (base.kind == TY_LIST || base.kind == TY_TUPLE)
               ? deref_or_any(base.elem)
               : scalar(TY_ANY);
}

/* One pass over a comprehension's filter and element. */
typedef struct {
    const velo_ast_node_t *node;
    type_t k;      /* element / dict key type, from pass 1 */
    type_t v;      /* dict value type (TY_ANY for a list / set) */
    type_t want_k; /* what the position expects of each (TY_ANY: nothing) */
    type_t want_v;
} tc_comp_pass_t;

/* @p e checked against @p want, or synthesised when nothing is wanted. A
 * slot type that drives a list literal's elements (tc_literal_elem_drives)
 * types the part the same way, so `[[x, None] for x in xs]` and
 * `[None for x in xs]` build the List[List[int | None]] / List[int | None]
 * the annotation asks for. */
static type_t
comp_part(tc_t *tc, const velo_ast_node_t *e, type_t want)
{
    if (want.kind == TY_ANY) {
        return check_expr(tc, e);
    }
    type_t got = check_expr_expected(tc, e, want);
    if (tc->failed || !tc_literal_elem_drives(want)) {
        return got;
    }
    if (!assignable(got, want)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
                "this comprehension's element is %s, which is not %s", tn(got),
                tc_a(tn(want)));
        return got;
    }
    mark_widen(e, got, want); /* an int into `float | None` */
    return want;
}

static void
comp_check_body(tc_t *tc, tc_comp_pass_t *cp)
{
    const velo_ast_node_t *node = cp->node;
    /* The element runs only for an item the filter kept, so a None test the
     * filter proves (`if v is not None`) holds there, as in a conditional
     * expression's arm. */
    tc_narrow_save_t sv = {.n = 0};
    if (node->items.count > 0) {
        require_bool_cond(tc, check_expr(tc, node->items.items[0]),
                          node->items.items[0], "a comprehension filter");
        tc_narrow_enter(tc, node->items.items[0], true, &sv);
    }
    cp->k = comp_part(tc, node->a, cp->want_k); /* element / dict key */
    cp->v = node->aux == VELO_AST_COMP_DICT
                ? comp_part(tc, node->b, cp->want_v) /* dict value */
                : scalar(TY_ANY);
    if (node->aux == VELO_AST_COMP_DICT || node->aux == VELO_AST_COMP_SET) {
        tc_check_key_insert(tc, node->a, cp->k, 0,
                            node->aux == VELO_AST_COMP_SET, node->a);
    }
    tc_narrow_leave(tc, &sv);
}

/* (The binder is not re-bound per pass: a handle binder cannot be moved, the
 * 'may share' rule refuses it first.) */
static void
comp_recheck(tc_t *tc, void *ctx)
{
    comp_check_body(tc, ctx);
}

/* `[e for k, v in d]` over a dict binds the key and the value, as the `for`
 * statement does: the iterable becomes `d.items()`, once (a re-check meets
 * the list of pairs). */
static type_t
comp_dict_items(tc_t *tc, velo_ast_node_t *node)
{
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, node->c);
    velo_ast_node_t *attr =
        derive_named(VELO_AST_ATTR, node->c, "items", (uint32_t)5);
    if (call == NULL || attr == NULL) {
        free(call);
        free(attr);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    attr->a = node->c;
    call->a = attr;
    node->c = call;
    return check_expr(tc, call);
}

/* `[e for k, v in it]` (the parser's tuple targets, node->ival of them): the
 * element must have that many positions, as a `for` statement's targets
 * require. */
static void
comp_targets_arity(tc_t *tc, const velo_ast_node_t *node, type_t elem)
{
    size_t want = (size_t)node->ival;
    size_t arity = 0;
    if (loop_unpack_is_struct(elem)) {
        arity = elem.sdecl->items.count;
    } else if (elem.kind == TY_TUPLE && elem.elems != NULL) {
        arity = elem.nelems;
    }
    if (arity == want || elem.kind == TY_ANY) {
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            "cannot destructure %s into %zu comprehension targets", tn(elem),
            want);
}

static type_t check_comprehension_body(tc_t *tc, const velo_ast_node_t *node,
                                       type_t want_k, type_t want_v);

/* A comprehension over a user generator whose element or filter has effects
 * (or whose generator takes a `mut` argument) is refused: Python pulls the
 * generator one element at a time, between element evaluations, while a
 * generator call outside a `for` collects its List first, so the two sides
 * would run in another order. */
type_t
check_comprehension(tc_t *tc, const velo_ast_node_t *node, type_t want_k,
                    type_t want_v)
{
    const bool outer_gen = tc->comp_src_gen;
    const bool outer_mut = tc->comp_src_mut;
    const bool outer_user = tc->comp_runs_user;
    tc->comp_src_gen = false;
    tc->comp_src_mut = false;
    tc->comp_runs_user = false;
    type_t t = check_comprehension_body(tc, node, want_k, want_v);
    tc->comp_src_gen = outer_gen;
    tc->comp_src_mut = outer_mut;
    tc->comp_runs_user = outer_user || tc->comp_runs_user;
    return t;
}

static type_t
check_comprehension_body(tc_t *tc, const velo_ast_node_t *node, type_t want_k,
                         type_t want_v)
{
    /* `[e for x in it if c]` / `{…}`: bind x to the iterable's element
     * type, type the element (and dict value) expr, and produce the
     * collection type. The optional filter (items[0]) is a BOOL
     * (require_bool_cond). `for x in E` over an enum is its members'
     * list literal (enum_iterable_rewrite). */
    const velo_ast_node_t *ced = enum_iterable_target(tc, node->c);
    if (ced != NULL &&
        !enum_iterable_rewrite(tc, &((velo_ast_node_t *)node)->c, ced)) {
        return scalar(TY_ANY);
    }
    type_t it = check_expr(tc, node->c);
    /* iterating reads keys; a dict's `k, v` pairs carry its values too */
    tc_key_readout(tc, node->c, it, 1, node->ival == 2 && it.kind == TY_DICT);
    bool src_gen = tc->comp_src_gen;
    const bool src_mut = tc->comp_src_mut;
    const bool iter_user = tc->comp_runs_user;
    tc->comp_runs_user = false;
    if (!tc->failed && node->ival == 2 && it.kind == TY_DICT) {
        it = comp_dict_items(tc, (velo_ast_node_t *)node);
    }
    type_t elem_ty = iter_elem_via_dunder(tc, &((velo_ast_node_t *)node)->c, it,
                                          node, "a comprehension iterates",
                                          /*allow_chan=*/false);
    if (!tc->failed && node->ival != 0) {
        comp_targets_arity(tc, node, elem_ty);
    }
    if (it.kind == TY_STRUCT && it.sdecl != NULL) {
        const velo_ast_node_t *iter = method_lookup(it.sdecl, "__iter__", 8);
        src_gen = src_gen || (iter != NULL && iter->is_generator);
    }
    /* The binder is scoped to the comprehension: the
     * parser renamed it to a spelling no source can write, so it is a
     * FRESH entry here, popped again below like a lambda's params --
     * which also keeps a task with many comprehensions from growing the
     * table by one entry each. */
    int saved = tc->nsyms;
    sym_define(tc, node->text, node->text_len, elem_ty, false, false);
    /* the binder inherits its iterable's root, like a
     * `for` variable (an element of a frozen value is frozen). */
    if (tc_type_freezable(elem_ty)) {
        sym_set_frozen(tc, node->text, node->text_len,
                       tc_expr_frozen_member(tc, node->c, 1, elem_ty));
    }
    /* The filter and the element run once per item, zero or many times:
     * a LOOP BODY to the flow walker (F3), head =
     * the state after the binder, checked to a fixpoint like a `for`
     * body. The exit is the last back edge met with the entry (zero
     * items). */
    sym_snap_t entry;
    sym_snap(tc, &entry);
    tc_loop_edges_t edges = {.entry_nsyms = entry.nsyms,
                             .outer_depth = tc->block_depth};
    tc_comp_pass_t cp = {.node = node, .want_k = want_k, .want_v = want_v};
    comp_check_body(tc, &cp);
    if (!tc->failed && src_gen && (tc->comp_runs_user || src_mut)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a comprehension over a generator whose element or filter "
                "has effects: Python runs them between the generator's steps, "
                "velo after its List is collected; write a `for` loop, or "
                "bind the List first");
    }
    tc->comp_runs_user = tc->comp_runs_user || iter_user;
    type_t k = cp.k;
    type_t v = cp.v;
    if (!tc->failed) {
        tc_loop_fix_t fx = {.loop = node,
                            .edges = &edges,
                            .entry = &entry,
                            .body_falls_through = true,
                            .recheck = comp_recheck,
                            .ctx = &cp};
        flow_loop_fixpoint(tc, &fx);
        sym_merge(tc, &entry, entry.nsyms);
    }
    sym_snap_free(&entry);
    tc->nsyms = saved;
    if (node->aux == VELO_AST_COMP_DICT) {
        (void)hashable_key_ok(tc, k, node, "dict key");
        return dict_of(elem_ptr(tc, k), elem_ptr(tc, v));
    }
    if (node->aux == VELO_AST_COMP_SET) {
        (void)set_element_ok(tc, k, node);
        return set_of(elem_ptr(tc, k));
    }
    return list_of(elem_ptr(tc, k));
}

bool
check_flatten_expected(tc_t *tc, const velo_ast_node_t *node, type_t expected,
                       type_t *out)
{
    if (expected.kind != TY_LIST || !velo_prelude_call_is_flatten(node)) {
        return false;
    }
    const size_t mark = tc->narmed;
    const velo_ast_node_t *arg = node->items.items[0];
    type_t xss = check_expr_expected(tc, arg, list_of(elem_ptr(tc, expected)));
    tc_arm_checked_arg(tc, arg, xss);
    *out = check_expr(tc, node);
    tc->narmed = mark;
    return true;
}

bool
check_comprehension_expected(tc_t *tc, const velo_ast_node_t *node,
                             type_t expected, type_t *out)
{
    bool dict = expected.kind == TY_DICT;
    if (node->kind == VELO_AST_COMPREHENSION &&
        node->aux == VELO_AST_COMP_LIST && expected.kind == TY_ARRAY) {
        /* Only the value of an Array binding, which the real pass
         * rewrites before checking it (typecheck_derive_acomp.c); the
         * provisional pass types it here as that Array. */
        if (!tc->quiet) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a comprehension builds an Array only as the value of a "
                    "binding annotated `Array[<format>]`, `Array[<format>, "
                    "n]` or `Tensor[<format>, [n]]`");
            *out = expected;
            return true;
        }
        (void)check_comprehension(tc, node, array_elem_type(expected),
                                  scalar(TY_ANY));
        *out = expected;
        record_node_type(tc, node, *out);
        return true;
    }
    if (node->kind != VELO_AST_COMPREHENSION ||
        !((node->aux == VELO_AST_COMP_LIST && expected.kind == TY_LIST) ||
          (node->aux == VELO_AST_COMP_SET && expected.kind == TY_SET) ||
          (dict && node->aux == VELO_AST_COMP_DICT))) {
        return false;
    }
    *out = check_comprehension(
        tc, node, deref_or_any(dict ? expected.key : expected.elem),
        dict ? deref_or_any(expected.elem) : scalar(TY_ANY));
    record_node_type(tc, node, *out);
    return true;
}

/* The future of a spawn into the innermost open Domain: CONTAINED when that
 * Domain is `isolate=True`, so `await h ! TaskFault` may observe its child's
 * fault. */
static type_t
spawn_future_of(tc_t *tc, const type_t *elem)
{
    type_t f = future_of(elem);
    f.contained = tc->n_domains > 0 && tc->domains[tc->n_domains - 1].isolate;
    return f;
}

bool
tc_prelude_mod(const tc_t *tc, uint16_t *out)
{
    const velo_ast_node_t *prog = tc->program;
    for (size_t m = 0; prog != NULL && prog->mod_paths != NULL &&
                       m < prog->nmod_paths && m <= UINT16_MAX;
         m++) {
        if (prog->mod_paths[m] != NULL &&
            strcmp(prog->mod_paths[m], VELO_PRELUDE_PATH) == 0) {
            *out = (uint16_t)m;
            return true;
        }
    }
    return false;
}

/* Whether task or method @p decl takes a function-typed parameter (the
 * prelude's `key=` helpers call it). */
static bool
decl_takes_fn(const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *prm = decl->items.items[i];
        if (prm->kind == VELO_AST_PARAM && prm->a != NULL &&
            prm->a->kind == VELO_AST_FUNC_TYPE) {
            return true;
        }
    }
    return false;
}

/* Whether task or method @p decl takes a `mut` parameter, which a generator
 * may change between its steps. */
static bool
decl_takes_mut(const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *prm = decl->items.items[i];
        if (prm->kind == VELO_AST_PARAM && prm->flag) {
            return true;
        }
    }
    return false;
}

void
tc_comp_note_call(tc_t *tc, const velo_ast_node_t *decl)
{
    uint16_t pmod = 0;
    if (decl != NULL && tc_prelude_mod(tc, &pmod) && decl->mod_id == pmod &&
        !decl_takes_fn(decl)) {
        return; /* enumerate, reversed, the helpers: pure over their args */
    }
    tc->comp_runs_user = true;
    if (decl != NULL && decl->is_generator) {
        tc->comp_src_gen = true;
        tc->comp_src_mut = tc->comp_src_mut || decl_takes_mut(decl);
    }
}

type_t
check_expr_impl(tc_t *tc, const velo_ast_node_t *node)
{
    /* Consume the "bare-statement" permission (see tc.coro_spawn_stmt_ok): only
     * THIS expression may be a fire-and-serve coroutine spawn; any sub-
     * expression checked below sees it cleared, so a coroutine spawn whose
     * result is used is rejected in the VELO_AST_SPAWN case. */
    bool coro_stmt_ok = tc->coro_spawn_stmt_ok;
    tc->coro_spawn_stmt_ok = false;
    switch (node->kind) {
    case VELO_AST_INT: {
        /* a literal the decoder refuses has no value (there is no
         * bignum). Reject it HERE, once, so neither backend reaches its own
         * "bad literal" arm: the VM's INT arm (compiler.c) and the C gate's
         * (codegen.c) are loud-failing backstops. A DECIMAL out of int64 range
         * gets the INT64_MIN hint; a prefixed 0x/0b/0o literal is a bit
         * pattern that wraps within 64 bits, so only one wider than that
         * fails; anything else (macro-built text) is simply malformed. */
        int64_t lit;
        if (node->text != NULL &&
            !velo_lang_parse_int_literal(node->text, node->text_len, &lit)) {
            const char *t = node->text;
            size_t n = node->text_len;
            bool decimal = n > 0;
            for (size_t k = 0; k < n; k++) {
                if (t[k] < '0' || t[k] > '9') {
                    decimal = false;
                }
            }
            bool prefixed = n > 2 && t[0] == '0' &&
                            (t[1] == 'x' || t[1] == 'X' || t[1] == 'b' ||
                             t[1] == 'B' || t[1] == 'o' || t[1] == 'O');
            if (decimal) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "integer literal %.*s is out of range for int "
                        "(64-bit); INT64_MIN is spelled "
                        "-9223372036854775807 - 1 or -0x8000000000000000",
                        (int)n, t);
            } else if (prefixed) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "integer literal %.*s does not fit in 64 bits", (int)n,
                        t);
            } else if (tc_is_size_literal(node)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "size literal %.*s is out of range for int (64-bit)",
                        (int)n, t);
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "integer literal %.*s is malformed", (int)n, t);
            }
        }
        return scalar(TY_INT);
    }
    case VELO_AST_DURATION: {
        /* a duration is folded to whole milliseconds at the
         * literal (`s` scales * 1000). One that overflows int64 -- the digit
         * run or the scaled value -- would wrap SILENTLY on both backends
         * (`9223372036854775807s` printed -1000). Reject it here, once, with
         * the shared decoder, so the backends' own "invalid duration
         * literal" arms are unreachable backstops. */
        int64_t ms;
        if (node->text != NULL &&
            !velo_lang_parse_duration_ms(node->text, node->text_len, &ms)) {
            if (!velo_lang_duration_shape_ok(node->text, node->text_len)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "duration literal %.*s is malformed",
                        (int)node->text_len, node->text);
                return scalar(TY_INT);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "duration literal %.*s is out of range (it is held as "
                    "whole milliseconds in a 64-bit int, so `s` is at most "
                    "9223372036854775s and every other unit's digits must "
                    "fit int64)",
                    (int)node->text_len, node->text);
        }
        return scalar(TY_INT);
    }
    case VELO_AST_FLOAT: {
        /* `1e400` is +inf on the VM and uncompilable C natively.
         * A literal that overflows double has no value; underflow
         * (`1e-400`) rounds to 0/denormal on both backends and stays legal. */
        double fv;
        if (node->text != NULL &&
            !velo_lang_parse_float_literal(node->text, node->text_len, &fv)) {
            if (!velo_lang_float_shape_ok(node->text, node->text_len)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "float literal %.*s is malformed", (int)node->text_len,
                        node->text);
                return scalar(TY_FLOAT);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "float literal %.*s is out of range for float (64-bit)",
                    (int)node->text_len, node->text);
        }
        return scalar(TY_FLOAT);
    }
    case VELO_AST_CHAR:
        return scalar(TY_CHAR);
    case VELO_AST_BYTES:
        /* The parser validated the body (velo_lang_bytes_unescape), so the
         * node is well-formed and types as the distinct kind. */
        return scalar(TY_BYTES);
    case VELO_AST_BOOL:
        return scalar(TY_BOOL);
    case VELO_AST_NONE:
        return scalar(TY_NONE);
    case VELO_AST_TRYPROP:
        return check_expr_tryprop(tc, node);
    case VELO_AST_IDENT: {
        if (node->text_len == 1 && node->text[0] == '_') {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'_' is the discard: it binds nothing, so there is "
                    "nothing to read; name the value instead");
            return scalar(TY_ANY);
        }
        const sym_t *s = sym_find(tc, node->text, node->text_len);
        if (s != NULL && sym_read_blocked(tc, s, node)) {
            return s->flow.ty;
        }
        if (s != NULL && !lambda_capture_crosses_ok(tc, s, node)) {
            return s->flow.ty; /* reported; the type still flows */
        }
        if (s != NULL && reject_parallel_outer_mutator(tc, s, node)) {
            return s->flow.ty;
        }
        if (s == NULL) {
            /* A `const` in scope: FOLD the reference into its value, so no
             * backend ever resolves a const — they only have to skip the decl.
             * One implementation of what a const means, rather than one per
             * backend that can drift. `pi` is why that is not hypothetical: as
             * a BUILTIN it was resolved once in the VM compiler and once here,
             * and the C backend — asked to resolve nothing — emitted a bare
             * `pi` that no C compiler has. It is a const in `math` now, and
             * folds like any other. */
            const velo_ast_node_t *cd =
                const_lookup(tc, node->text, node->text_len);
            if (cd != NULL) {
                return fold_const_ref(tc, (velo_ast_node_t *)node, cd);
            }
            /* A bare task name used as a value is a function value carrying the
             * task's signature (its sig table entry is stable for the check).
             */
            const tc_sig_t *tsig = sig_lookup(tc, node->text, node->text_len);
            if (tsig != NULL) {
                /* A GENERIC task-as-value has no concrete instantiation to bind
                 * a specialization to (the monomorphizing backends pick one
                 * from a call's arguments, and a bare value has none): codegen
                 * cannot emit it, and the VM would silently close over its base
                 * specialization. Reject it — a function value must have a
                 * concrete type. */
                if (tsig->decl != NULL &&
                    velo_ast_decl_is_generic(tsig->decl)) {
                    tc_fail(
                        tc, VELO_ERROR_LANG_TYPE, node,
                        "generic task '%.*s' cannot be used as a value; a "
                        "function value must have a concrete type (call it, "
                        "or wrap it in a non-generic task)",
                        (int)node->text_len, node->text);
                    return scalar(TY_ANY);
                }
                if (tc_reject_entry_main_use(tc, node, tsig->decl,
                                             "used as a value")) {
                    return scalar(TY_ANY);
                }
                if (tc_reject_bodyless_task_value(tc, node, tsig->decl)) {
                    return scalar(TY_ANY);
                }
                if (tc_reject_generator_value(tc, node, tsig->decl)) {
                    return scalar(TY_ANY);
                }
                type_t fv = (type_t){.kind = TY_FUNC, .sig = tsig};
                if (tc_optional_func_refused(tc, node, fv)) {
                    return scalar(TY_ANY);
                }
                /* this arm is reached ONLY when `s == NULL` above
                 * (no local/param/const of this name), so a same-named task
                 * is genuinely what this IDENT names — stamp it so
                 * codegen's ident_value_task_decl never has to re-derive
                 * "is this name shadowed" by scanning for a task of the
                 * same spelling. */
                record_resolved_decl(tc, node, tsig->decl);
                return (type_t){.kind = TY_FUNC, .sig = tsig};
            }
            if (name_eq(node, "__name__")) {
                return fold_module_name(tc, (velo_ast_node_t *)node);
            }
            /* The name may exist and simply be out of scope — another module
             * declares the const and this one never imported it. Say that,
             * rather than send the reader hunting for a typo in a name spelled
             * right. The same courtesy a call already gets (see sig_lookup_any
             * below the native table). */
            if (const_lookup_any(tc, node->text, node->text_len) != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "'%.*s' is not imported (it is a const declared in "
                        "another module; name it in that module's `from … "
                        "import`)",
                        (int)node->text_len, node->text);
                return scalar(TY_ANY);
            }
            /* A package qualifier read as a value: when a local hides its
             * head (`gpu = …; gpu.cuda`), say that first. */
            (void)tc_module_base(tc, node);
            if (!tc->failed && node->text_len == 5 &&
                memcmp(node->text, "sleep", 5) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "unbound name 'sleep': `import time`, then "
                        "`time.sleep(<duration>)`");
                return scalar(TY_ANY);
            }
            for (int di = 0; !tc->failed && di < tc->n_domains; di++) {
                if (tc->domains[di].len == node->text_len &&
                    memcmp(tc->domains[di].name, node->text, node->text_len) ==
                        0) {
                    tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                            "'%.*s' names a Domain, which is not a value: "
                            "`%.*s.cancel()` is a statement of its own",
                            (int)node->text_len, node->text,
                            (int)node->text_len, node->text);
                    return scalar(TY_ANY);
                }
            }
            tc_fail(tc, VELO_ERROR_LANG_NAME, node, "unbound name '%.*s'",
                    (int)node->text_len, node->text);
            return scalar(TY_ANY);
        }
        return tc_read_local(node, s);
    }
    case VELO_AST_LAMBDA: {
        /* Persist the lambda's function type on its node (the expected-type
         * path already records; do the same here) so the C backend can lower an
         * unannotated `f = lambda …` to a native closure. */
        type_t t = check_lambda(tc, node, NULL);
        if (tc_optional_func_refused(tc, node, t)) {
            return scalar(TY_ANY);
        }
        record_node_type(tc, node, t);
        return t;
    }
    case VELO_AST_COND: {
        /* `X if C else Y`: the condition is a BOOL —
         * require_bool_cond, the SAME rule every other condition-taking form
         * uses (truthiness is gone). The two arms are joined with type_join,
         * the same primitive a return's fixpoint and a literal's element
         * inference already use: an unjoinable pair — including a
         * bare `None` arm against a non-`None`-typed other arm, exactly as
         * for a list literal or a return fixpoint — is a compile error, never
         * a box; a caller who wants "T or nothing" names a sum type that
         * includes `None` explicitly, the same as everywhere else in this
         * checker. */
        require_bool_cond(tc, check_expr(tc, node->a), node->a,
                          "a conditional expression's condition");
        tc_narrow_save_t sv;
        tc_narrow_enter(tc, node->a, true, &sv);
        type_t then_t = check_expr(tc, node->b);
        tc_narrow_leave(tc, &sv);
        tc_narrow_enter(tc, node->a, false, &sv);
        type_t else_t = check_expr(tc, node->c);
        tc_narrow_leave(tc, &sv);
        return cond_expr_join(tc, node, then_t, else_t);
    }
    case VELO_AST_UNARY: {
        if (node->op == VELO_TOK_STAR) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a `*` spread is only allowed as a call argument");
            return scalar(TY_ANY);
        }
        type_t v = check_expr(tc, node->a);
        if (node->op == VELO_TOK_KW_NOT) {
            /* `not x` negates a BOOL (the truthiness removal). */
            require_bool_cond(tc, v, node->a,
                              node->flag ? "an `assert` condition"
                                         : "a 'not' operand");
            return scalar(TY_BOOL);
        }
        if (node->op == VELO_TOK_TILDE) {
            /* `~f` on a `@flags` enum is the BOUNDED complement — the other
             * members' bits (`mask & ~f`, mask = OR of every member value:
             * velo_ast_enum_mask), so the result never carries bits outside
             * the enum's universe and stays in the enum type. Both backends
             * emit the bounded form from the same mask. */
            if (v.kind == TY_ENUM && v.sdecl != NULL &&
                enum_is_flags(v.sdecl)) {
                return v;
            }
            if (!is_int_like(v.kind)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "unary '~' requires an integer, got %s", tn(v));
            }
            return scalar(TY_INT);
        }
        if (node->op == VELO_TOK_PLUS) {
            /* Unary `+` is the identity on a number (a bool becomes its int
             * value, as `-` does); there is no `__pos__`. */
            if (!is_number(v)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "unary '+' requires a number, got %s", tn(v));
            }
            if (v.kind == TY_BOOL) {
                return scalar(TY_INT);
            }
            return scalar(v.kind == TY_ANY ? TY_ANY : v.kind);
        }
        {
            /* A struct defining __neg__ backs unary `-` (DN3). Before the
             * numeric refusal, so the dunder is what a struct operand
             * reaches; try_neg_dunder declines for anything else. */
            type_t neg_ret;
            if (try_neg_dunder(tc, (velo_ast_node_t *)node, v, &neg_ret)) {
                return neg_ret;
            }
        }
        if (!is_number(v)) {
            char hbuf[64];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "unary '-' requires a number, got %s%s", tn(v),
                    unary_neg_dunder_hint(v, hbuf, sizeof hbuf));
        }
        /* -bool is an int (Python); -float stays float, -int stays int. */
        if (v.kind == TY_BOOL) {
            return scalar(TY_INT);
        }
        return scalar(v.kind == TY_ANY ? TY_ANY : v.kind);
    }
    case VELO_AST_STRING:
        return scalar(TY_STRING);
    case VELO_AST_FSTRING:
        /* The parser desugars every f-string to a concat of str() calls, so a
         * raw FSTRING node never reaches here; guard defensively. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: f-string not lowered");
        return scalar(TY_STRING);
    case VELO_AST_META:
        /* A compile-time expression in a VALUE position — `@typename(x)`, which
         * this REWRITES into the string literal it evaluates to. (`@typeof` is
         * a type, and says so here.) */
        return check_meta_expr(tc, node);
    case VELO_AST_META_QUOTE:
        /* A `@quote(...)` reaching an ORDINARY expression position — not
         * consumed by macro_task_shape as a `@macro` task's `return` value
         * (docs/macros-design.md DEC-MACRO-3). Unlike `@if`/`@for`, which the
         * checker always folds before either backend can see one, a stray
         * `@quote` here is a genuine program error (a user wrote it somewhere
         * it does not belong) and must be refused HERE, with a diagnostic
         * that names the rule — not left to fall through to the generic
         * "expression has no static type" note above, or to a backend's
         * `internal:` refusal arm (which exists for the checker-LESS compile
         * path, not for this one). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'@quote' is only legal as a '@macro' task's 'return' value "
                "(docs/macros-design.md DEC-MACRO-3)");
        return scalar(TY_ANY);
    case VELO_AST_BINARY:
        return check_binary(tc, node);
    case VELO_AST_CHAIN:
        return check_chain(tc, node);
    case VELO_AST_CHAIN_REF:
        return check_chain_ref(tc, node);
    case VELO_AST_CALL:
        return check_call(tc, node);
    case VELO_AST_ATTR: {
        const velo_ast_node_t *saved_read = tc->lend_field_read;
        if (tc_lend_field_blocked(tc, node)) {
            return scalar(TY_ANY);
        }
        type_t t = check_expr_attr(tc, node);
        tc->lend_field_read = saved_read;
        return t;
    }
    case VELO_AST_LIST:
        return check_seq_literal(tc, node, scalar(TY_ANY));
    case VELO_AST_TUPLE:
        return check_tuple_literal(tc, node, scalar(TY_ANY));
    case VELO_AST_DICT:
        return check_dict_literal(tc, node, scalar(TY_ANY), scalar(TY_ANY));
    case VELO_AST_SET: {
        /* Fold element types; elements must pass set_element_ok. */
        type_t elem = scalar(TY_ANY);
        for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
            type_t e = check_expr(tc, node->items.items[i]);
            (void)set_element_ok(tc, e, node);
            elem = join_literal_elem(tc, elem, e, i == 0);
        }
        reject_any_literal(tc, node, elem, "elements");
        for (size_t i = 0; i < node->items.count; i++) {
            tc_check_key_insert(tc, node->items.items[i], elem, 0, true,
                                node->items.items[i]);
        }
        return set_of(elem_ptr(tc, elem));
    }
    case VELO_AST_COMPREHENSION:
        return check_comprehension(tc, node, scalar(TY_ANY), scalar(TY_ANY));
    case VELO_AST_INDEX: {
        return check_expr_index(tc, node);
    }
    case VELO_AST_SLICE: {
        type_t base = check_expr(tc, node->a);
        if (slices_unpack_temp(node) && base.kind != TY_LIST &&
            base.kind != TY_ANY) {
            /* parser_stmt.c's starred-target desugar: Python's `rest` is a
             * list, which only a List's slice is. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a starred target unpacks a List, got %s", tn(base));
            return scalar(TY_ANY);
        }
        /* Each present bound must be an integer (bool is int; a float is
         * rejected, matching the index rule and both backends). An omitted
         * bound (NULL) is fine — it defaults to the start / end. */
        if (node->b != NULL) {
            type_t lo = check_expr(tc, node->b);
            if (!is_int_like(lo.kind)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a slice bound must be an integer, got %s", tn(lo));
            }
        }
        if (node->c != NULL) {
            type_t hi = check_expr(tc, node->c);
            if (!is_int_like(hi.kind)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a slice bound must be an integer, got %s", tn(hi));
            }
        }
        /* A third `:step` segment rides `items[0]`; typed
         * the same as the other two bounds. A LITERAL zero (`xs[::0]`) is a
         * compile error — the checker can see it, so it improves on
         * range()'s fault-only zero-step check (its equivalent constant is
         * still a runtime fault, since range() predates this rule). A
         * non-literal step may still be dynamically zero, which is a runtime
         * fault on both backends, mirroring range(). */
        if (node->items.count > 0) {
            const velo_ast_node_t *step = node->items.items[0];
            type_t st = check_expr(tc, step);
            if (!is_int_like(st.kind)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a slice step must be an integer, got %s", tn(st));
            }
            int64_t sv = 0;
            if (const_int_index(step, &sv) && sv == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a slice step may not be zero");
            }
        }
        if (base.kind == TY_ARRAY) {
            /* `t[lo:hi]` — THE RUN-TIME ROW RANGE (classifier C6),
             * `t.slice[lo, hi]()`'s twin for bounds that are not compile-time
             * constants: a mini-batch, which is the shape a training loop is
             * written in. Rank-preserving like the bracketed spelling, and a
             * VIEW like it — the receiver's type is what says so, and a
             * string's or list's slice keeps COPYING because those types have
             * no view concept at all.
             *
             * AXIS 0 BECOMES DYNAMIC, always, even where both bounds fold:
             * one rule rather than a folding arm beside a run-time one, and
             * the extent is C2's `_` either way. The agreement checks a
             * consumer makes are the run-time half the dynamic-shape rule
             * already specifies.
             *
             * BOTH BOUNDS REQUIRED, NO STEP — each refused by name below
             * rather than quietly defaulted, because a tensor slice's step is
             * a compile-time constant at the bracketed spelling (DEC-65-2/3/4)
             * and admitting a run-time one here would give one operation two
             * rules about the same argument. */
            if (node->b == NULL || node->c == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a Tensor row range needs both bounds: `t[lo:hi]` "
                        "(%s has no default bound)",
                        tn(base));
                return base;
            }
            if (node->items.count > 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a Tensor row range takes no step; the strided view "
                        "is `t.slice[lo, hi, step]()`, whose step is a "
                        "compile-time constant");
                return base;
            }
            int64_t dims[VELO_TENSOR_MAX_RANK];
            for (uint8_t k = 0; k < base.ndim; k++) {
                dims[k] = base.dims[k];
            }
            dims[0] = VELO_LT_ARRAY_DYNAMIC;
            return tensor_of(base.dtype, dims, base.ndim);
        }
        /* `s[a:b]` -> a substring (str); `xs[a:b]` -> a NEW list of the SAME
         * element type. Only strings and lists slice — a tuple, range or dict
         * does not, and a struct has no slice dunder (unlike `[]`/__getitem__),
         * so it is a type error rather than a rewrite. */
        if (base.kind == TY_STRING) {
            return scalar(TY_STRING);
        }
        if (base.kind == TY_BYTES) {
            return scalar(TY_BYTES); /* a fresh bytes; str's clamping rule
                                        and zero-step fault */
        }
        if (base.kind == TY_LIST) {
            return base;
        }
        if (base.kind == TY_ANY) {
            return scalar(TY_ANY);
        }
        if (base.kind == TY_SHARED_LIST) {
            /* The range of one snapshot: the plain List copied out of it. */
            return tc_shared_snapshot_slot(tc, &((velo_ast_node_t *)node)->a,
                                           node, base, "slicing");
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "slicing requires a string, bytes, or list, got %s", tn(base));
        return scalar(TY_ANY);
    }
    case VELO_AST_SPAWN: {
        /* `spawn f() inside d` must name the INNERMOST open Domain —
         * the shadowing rule, now in the ONE checker both backends run.
         * Both already REFUSED a wrong name (the VM by this rule, the
         * native path by the gate's blanket decline) — what this buys is
         * the real NAME error on both, from one copy. Outside any
         * Domain is rejected here too. Same code and message as the
         * VM's arm (defence-in-depth now). The parser always expects the
         * inside-IDENT, so no NULL guard (matching the CANCEL arm). */
        if (tc->n_domains == 0) {
            tc_fail(tc, VELO_ERROR_LANG_RUNTIME, node,
                    "spawn is only allowed inside a Domain block");
            return scalar(TY_ANY); /* poisoned — no double-report */
        }
        if ((node->text_len != tc->domains[tc->n_domains - 1].len ||
             memcmp(node->text, tc->domains[tc->n_domains - 1].name,
                    node->text_len) != 0)) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                    "spawn refers to an unknown domain '%.*s'",
                    (int)node->text_len, node->text);
            return scalar(TY_ANY); /* poisoned — no double-report */
        }
        /* A BLOCKING `@extern` function is a C call, not a task, so it cannot
         * be spawned (and, transitively, cannot be `await`ed). A COROUTINE
         * `@extern` (coroutine=True) IS a spawn-service module task —
         * spawnable. Catch a direct `spawn f(...)` on a blocking extern fn. */
        const velo_ast_node_t *call = node->a;
        /* A spawn's target must be a plain, statically-resolvable NAMED
         * TASK — exactly what compile_expr's VM SPAWN arm requires
         * (coro_lookup / fn_lookup on a bare IDENT, or module_fn_lookup on a
         * MODULE-DOTTED callee) and what the native gate's
         * spawn_target_decl requires (callee_task_decl's IDENT-or-dotted
         * resolution, or it returns NULL and the gate declines). check_call
         * below happily types a METHOD call through any receiver (protocol,
         * struct, sum), or a call through a function VALUE — every one of
         * those type-checks fine today and then either fails late on the VM
         * ("spawn requires a named task" / "unknown task") or, worse, an
         * IDENT that a local variable shadows silently spawns the unrelated
         * TOP-LEVEL task of the same name (fn_lookup ignores the shadow —
         * measured: `other = worker; spawn other(...)` runs
         * `other`, not `worker`). Reject every one of those shapes here, at
         * the one checker both backends share, instead of letting either
         * backend discover it late or wrong.
         *
         * A module-DOTTED callee (`spawn m.f(...) inside d`) is admitted —
         * both backends have a real dotted spawn resolver
         * (VM:
         * module_fn_lookup; native: callee_task_decl via spawn_target_decl).
         * It resolves through spawn_dotted_task_sig, the SAME module_lookup +
         * module_member_sig pair the plain dotted CALL arm above uses, so
         * "is `m` a module qualifier, not a local `m` this shadows" and
         * "does `m` have a member named this" agree with the ordinary
         * (non-spawn) dotted call rule — an alias (`import lib as l`)
         * resolves the same way for both. */
        if (call != NULL && call->kind == VELO_AST_CALL) {
            const velo_ast_node_t *tgt = call->a;
            bool dotted = tgt != NULL && tgt->kind == VELO_AST_ATTR &&
                          tc_module_base(tc, tgt->a) >= 0;
            if (tgt == NULL || (tgt->kind != VELO_AST_IDENT && !dotted)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                        "spawn needs a named task; call the method (or "
                        "dotted/dynamic callee) from inside a task and spawn "
                        "that task instead");
                return future_of(elem_ptr(tc, scalar(TY_ANY)));
            }
            if (dotted) {
                /* Private-name check FIRST, exactly like the plain dotted
                 * CALL arm above (velo_ast_name_is_private tests the
                 * LEXEME, not whether a member of that name exists), so a
                 * `_child` target reads as private rather than unknown. */
                if (velo_ast_name_is_private(tgt->text, tgt->text_len) &&
                    !velo_ast_private_reaches(
                        tc->program, (uint16_t)tc_module_base(tc, tgt->a),
                        tc->cur_mod)) {
                    tc_fail(tc, VELO_ERROR_LANG_NAME, tgt,
                            "'%.*s' is private to module '%.*s'",
                            (int)tgt->text_len, tgt->text,
                            (int)tgt->a->text_len, tgt->a->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
                const tc_sig_t *msig = spawn_dotted_task_sig(tc, tgt);
                if (msig == NULL) {
                    tc_fail(tc, VELO_ERROR_LANG_NAME, tgt,
                            "unknown task '%.*s.%.*s'", (int)tgt->a->text_len,
                            tgt->a->text, (int)tgt->text_len, tgt->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
                /* A body-less decl (an `@extern`, blocking or coroutine) has
                 * no cross-module spawn support today: the VM's coro_lookup
                 * / build_coro_table are FLAT-name lookups with no module
                 * filter (a same-named coroutine extern in two modules
                 * would collide), and native's coroutine-spawn lowering is
                 * unmodelled for a dotted target. Declined explicitly rather
                 * than silently mis-resolving or reaching either backend's
                 * unbuilt path. */
                if (msig->decl == NULL || msig->decl->b == NULL) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, tgt,
                            "cannot spawn '%.*s.%.*s': a dotted spawn target "
                            "must be an ordinary task in that module, not an "
                            "'@extern' (cross-module extern/coroutine spawn "
                            "is unsupported)",
                            (int)tgt->a->text_len, tgt->a->text,
                            (int)tgt->text_len, tgt->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
            } else {
                /* sig_lookup FIRST: "a local value shadows the task name" is
                 * only a true statement when a task of that name actually
                 * exists to be shadowed. Checked the other way round (review
                 * finding), `h: int = 5; spawn h() inside d` — no task named
                 * `h` anywhere — got the shadow wording despite nothing of
                 * that name existing to shadow. With the task's existence
                 * checked first, that shape now reports "unknown task 'h'"
                 * (truthful: there isn't one), and the shadow wording is
                 * reserved for when a local genuinely hides a same-named
                 * task. */
                if (sig_lookup(tc, tgt->text, tgt->text_len) == NULL) {
                    tc_fail(tc, VELO_ERROR_LANG_NAME, tgt,
                            "unknown task '%.*s'", (int)tgt->text_len,
                            tgt->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
                if (sym_find(tc, tgt->text, tgt->text_len) != NULL) {
                    tc_fail(tc, VELO_ERROR_LANG_NAME, tgt,
                            "cannot spawn '%.*s': a local value shadows the "
                            "task name here",
                            (int)tgt->text_len, tgt->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
            }
        }
        bool coro_spawn = false;
        if (call != NULL && call->kind == VELO_AST_CALL && call->a != NULL &&
            call->a->kind == VELO_AST_IDENT) {
            const tc_sig_t *s =
                sig_lookup(tc, call->a->text, call->a->text_len);
            if (s != NULL && s->decl != NULL &&
                s->decl->kind == VELO_AST_TASK_DECL && s->decl->b == NULL) {
                coro_spawn = velo_lang_meta_is_coroutine_extern(s->decl);
                if (coro_spawn && node->b != NULL) {
                    /* A coroutine `@extern` child is minted by
                     * velo_module_spawn_v, which never sees a velo task
                     * header — both backends drop the clause on this path.
                     * Refused for the same reason `@priority` is refused on the
                     * declaration: accepting-and-ignoring makes the clause read
                     * as doing something. */
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node->b,
                            "a coroutine '@extern' spawn takes no 'priority': "
                            "'%.*s' is minted by its module, with no velo task "
                            "header to schedule",
                            (int)call->a->text_len, call->a->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
                if (!coro_spawn) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "cannot spawn '%.*s': an '@extern' function is a "
                            "blocking C call, not a task",
                            (int)call->a->text_len, call->a->text);
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
            }
        }
        /* The band's own type, once the positions that take NO band have been
         * ruled out above — "this spawn takes no priority" is the more specific
         * thing to say, and saying it must not depend on the band's type
         * resolving. Checked before the paths below return, so every one of
         * them has validated it. */
        if (node->b != NULL) {
            check_spawn_priority(tc, node->b);
            if (tc->failed) {
                return future_of(elem_ptr(tc, scalar(TY_ANY)));
            }
        }
        if (call != NULL && call->kind == VELO_AST_CALL && call->a != NULL &&
            (call->a->kind == VELO_AST_IDENT ||
             call->a->kind == VELO_AST_ATTR)) {
            /* The gate above has already proven @p call->a resolves — either
             * a bare IDENT task (sig_lookup) or a module-dotted one
             * (spawn_dotted_task_sig) — so this is a re-lookup
             * of an already-validated target, not a fresh admissibility
             * decision. */
            const tc_sig_t *s =
                call->a->kind == VELO_AST_IDENT
                    ? sig_lookup(tc, call->a->text, call->a->text_len)
                    : spawn_dotted_task_sig(tc, call->a);
            if (s != NULL && s->ret.kind == TY_ERRUNION) {
                /* A FALLIBLE spawn (docs/lang/error-model.md, the boundary
                 * slice): the future carries the UNION — `await h` yields
                 * `T ! E` in the awaiting task, handled by the ordinary
                 * rules (`!` propagates iff the awaiter's error set covers
                 * the callee's; `match` handles). A child that `fail`s
                 * RESOLVES its future with the error half — a value; a
                 * child that FAULTS still crash-propagates. The old fence
                 * ("does not cross a task boundary") is lifted here. */
                /* in_spawn_call is consumed at the top of check_task_sig_call,
                 * before any call argument is checked, so a nested call does
                 * not inherit it. */
                tc->in_spawn_call = true;
                /* The CALL's type, not s->ret: a generic task's union has its
                 * ok half substituted per instantiation. */
                type_t fr = check_call(tc, call);
                tc->in_spawn_call = false;
                if (tc->failed) {
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
                mark_moved_spawn_args(tc, node, call);
                if (tc->failed || !spawn_result_ok(tc, fr, call)) {
                    return future_of(elem_ptr(tc, scalar(TY_ANY)));
                }
                return spawn_future_of(tc, elem_ptr(tc, fr));
            }
        }
        /* THE v1 ARRAY FENCE'S CROSSING HALF IS GONE.
         * A spawned task's `Array`/`Tensor` PARAMETER
         * and its RESULT both cross by ALIGNED DEEP COPY now — the VM
         * snapshots the argument at the spawn and deep-copies the result into
         * the owner's pools; natively both go through velo_cgarray_copy into a
         * transferable region. The parallel-for exception is
         * the only SHARED Array
         * crossing (`pfor_spawn`, both ends of the edge — ast.h); it needs no
         * fence of its own, because the ordinary path is a copy rather than a
         * refusal. */
        /* Validate the spawned call; reject a struct argument (task boundary).
         * The future carries the spawned task's return type so a later `await`
         * resolves to a concrete static type. `in_extern_spawn` lets a
         * coroutine extern's call through check_call (it is spawn-only
         * elsewhere). */
        bool saved = tc->in_extern_spawn;
        tc->in_extern_spawn = coro_spawn;
        /* Consumed first by check_task_sig_call, before any call argument
         * is checked. */
        tc->in_spawn_call = !coro_spawn;
        type_t r = check_call(tc, node->a);
        tc->in_extern_spawn = saved;
        tc->in_spawn_call = false;
        if (!coro_spawn && !tc->failed) {
            /* A coroutine spawn's args are minted by velo_module_spawn_v, not
             * bound into an ordinary task's param list -- mark_moved_spawn_args
             * reads the callee's OWN tc_sig_t params, which do not describe
             * that shape, so it is skipped for coro_spawn (mirrors the
             * array_fence skip above, one scope over). */
            mark_moved_spawn_args(tc, node, node->a);
            if (tc->failed || !spawn_result_ok(tc, r, node->a)) {
                return future_of(elem_ptr(tc, scalar(TY_ANY)));
            }
        }
        /* A coroutine spawn is FIRE-AND-SERVE: it yields no result future (it
         * communicates over a channel and is joined by its Domain when the
         * scope closes), so it is a STATEMENT — its result cannot be bound,
         * awaited, or passed. Allowed only as the immediate expression of a
         * statement (coro_stmt_ok); anywhere else is a type error. This keeps
         * BOTH backends agreeing off the one checker (codegen lowers only a
         * bare coroutine spawn; the VM the same). */
        if (coro_spawn) {
            if (!coro_stmt_ok) {
                tc_fail(
                    tc, VELO_ERROR_LANG_TYPE, node,
                    "a coroutine '@extern' spawn is fire-and-serve: it is a "
                    "statement (it talks over a channel and is joined by its "
                    "Domain), so its result cannot be bound, awaited, or "
                    "passed");
            }
            return scalar(TY_NONE);
        }
        return spawn_future_of(tc, elem_ptr(tc, r));
    }
    case VELO_AST_AWAIT: {
        type_t f = check_expr(tc, node->a);
        /* await yields the future's element type (the spawned task's return
         * type), which must be STATICALLY KNOWN: a non-future, or a future with
         * no tracked element (elem == NULL — a bare `Future`, or a spawn whose
         * callee's return type is not known here, e.g. a forward reference) is
         * a type error, not a boxed `any`. This keeps the language fully static
         * — `await` never produces TY_ANY — so no runtime value is ever
         * untyped. */
        if (f.kind != TY_FUTURE || f.elem == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "await requires a future with a statically known element "
                    "type (the spawned task's return type); got %s",
                    tn(f));
            return scalar(TY_ANY);
        }
        /* The await edge of the rule (spawn_result_ok is the spawn
         * edge): a future's element can only come from a spawn, so this is
         * the belt for a future reaching here by another route. */
        bool open = false;
        if (tc_type_reaches_chan(tc, *f.elem, &open)) {
            tc_reach_fail(tc, TC_REACH_AWAIT, *f.elem, node);
            return scalar(TY_ANY);
        }
        if (open) {
            tc_defer_reach(tc, TC_REACH_AWAIT, *f.elem, *f.elem, node);
        }
        /* The E5 crossing happens HERE
         * (the value is copied out of the finished child), so every REFUSE
         * cell is refused here, at any depth: a File, a future, or a File /
         * Socket / Chan / future in a field, an element, a tuple position, a
         * sum variant, a fallible ok half -- the shapes the VM refused at
         * run time ("awaited task failed"), now a belt there
         * (result_holder_adopt). One walk, the crossing table's cells. */
        type_t hit;
        if (tc_type_cross_refused(tc, *f.elem, VELO_LANG_CROSS_AWAIT_RESULT,
                                  &hit, node)) {
            tc_cross_fail(tc, VELO_LANG_CROSS_AWAIT_RESULT, *f.elem, hit, node);
            return scalar(TY_ANY);
        }
        if (node->text != NULL) {
            return await_fault_view(tc, node, f);
        }
        return *f.elem;
    }
    case VELO_AST_KWARG:
        /* A keyword argument consumed by a task-call binding or a struct
         * constructor (ctor_keywords_to_fields) never reaches here, and neither
         * does an `Array[…]` / `Tensor[…]` bracket's `device=host`
         * (bracket_split_device takes it off the vector before anything is
         * checked) — so reaching check_expr means it was written where neither
         * is, as in `xs[k=1]`. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "keyword argument '%.*s' is only allowed in a task call or "
                "a struct constructor, or "
                "as an `Array[…]` / `Tensor[…]` bracket's `device=host`",
                (int)node->text_len, node->text);
        return scalar(TY_ANY);
    default:
        return scalar(TY_ANY);
    }
}
