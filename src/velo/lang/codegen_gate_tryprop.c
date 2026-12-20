/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_gate_tryprop.c
 * @brief C backend gates: postfix-`!` roots and park operands.
 *
 * The postfix-`!` (try-propagation) root and discard gates, the park-operand
 * predicates and the nested try-propagation walks.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* True if @p n is a call to a user task that returns None (a
 * CT_VOID/result-less task). Such a call is native only in statement position
 * (its result is discarded); the checker forbids using None as a value, so it
 * never appears mid-expression. Lets the void call past native_expr_ok's
 * native-type gate. */
bool
call_returns_void(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_CALL || n->a == NULL) {
        return false;
    }
    if (call_is_user_task(n)) {
        const velo_ast_node_t *decl = callee_task_decl(cg, mod, n);
        return decl != NULL && task_ret_ctype(cg, decl) == CT_VOID;
    }
    /* A method call `recv.m(...)` on a CONCRETE struct receiver (the checker
     * recorded its struct index in aux >= 0): void iff the resolved method's
     * return is None. Until this arm existed, `c.set7()` on a `-> None`
     * method failed the value-type gate and declined the whole program — the
     * natural OO shape (a self-mutating void method) was gate-blocked, found
     * by velofmt's slice-1.5 probes (gap G6). */
    if (n->a->kind == VELO_AST_ATTR &&
        n->a->aux != VELO_AST_ATTR_MODULE_MEMBER && n->aux >= 0) {
        const velo_ast_node_t *sdecl = expr_struct(n->a->a);
        const velo_ast_node_t *m =
            sdecl != NULL ? method_of(sdecl, n->a->text, n->a->text_len) : NULL;
        return m != NULL && task_ret_ctype(cg, m) == CT_VOID;
    }
    /* An ENUM receiver: never annotated with a struct index (aux < 0), so
     * its method resolves by the receiver's type decl (callee_method_decl). */
    if (n->a->kind == VELO_AST_ATTR &&
        n->a->aux != VELO_AST_ATTR_MODULE_MEMBER &&
        ctype_of(n->a->a) == CT_ENUM) {
        const velo_ast_node_t *m = callee_method_decl(cg, n);
        return m != NULL && task_ret_ctype(cg, m) == CT_VOID;
    }
    /* A PROTOCOL receiver: void iff the protocol's SLOT returns
     * None — `b.bump()`, `m.k.bump()` (a `mut self` slot mutates through the
     * cgproto's object pointer like any other). Its call lowers through the
     * tag-dispatch helper (emit_native_dispatch_helpers), whose void form —
     * a bare `return;` on a None receiver, call-then-break arms — was
     * written for this and declined until now. */
    if (n->a->kind == VELO_AST_ATTR &&
        n->a->aux != VELO_AST_ATTR_MODULE_MEMBER &&
        ctype_of(n->a->a) == CT_PROTOCOL) {
        const velo_ast_node_t *pd = protocol_decl_of_type(n->a->a->rtype);
        const velo_ast_node_t *slot =
            pd != NULL ? method_of(pd, n->a->text, n->a->text_len) : NULL;
        return slot != NULL && task_ret_ctype(cg, slot) == CT_VOID;
    }
    return false;
}

/* A postfix-`!` in a ROOT position (LET init / plain assign RHS / return
 * value / a bare discarded statement): the operand must be a
 * natively-lowering error union and the narrowed ok type native. The
 * enclosing task's fallibility (and the error-set superset) is the checker's
 * guarantee; the SYNC-only restriction is the async walkers', which have no
 * TRYPROP arm and decline.
 *
 * The operand's own admission SPLITS on whether it is a sync-call-to-async
 * root: a plain CALL — `f() !` where f is an ordinary sync task
 * — goes through native_expr_ok exactly as it always did. A CALL to an
 * effectively-ASYNC callee (`http.read_request(s) !`) has no plain symbol
 * for native_expr_ok's generic call arm to name (task_emits_plain_fn is
 * false for it), so that arm declines it outright — call_to_async_ok is the
 * gate that actually judges such a call, lowering it as an implicit
 * spawn + immediate await. Without this split, EVERY fallible async task's
 * result was unreachable through `!` no matter how eu_cname_buf's ok-half
 * whitelist widened: the operand declined one gate earlier than the ok-half
 * check even ran.
 *
 * ONE BODY, TWO PUBLIC FORMS split on @p discarded: the BOUND
 * root (native_tryprop_root_ok: a LET init, a plain `=`) and the DISCARDED
 * one (native_tryprop_discard_ok: a bare statement -- the
 * EXPR_STMT arm, stmt_is_async_call_root's bare arm, domain_branch_ok's
 * bare arm -- and a `return f() !`). Every rule but the `None ! E` operand
 * is shared, so a discarded root can never admit a shape a bound one refuses
 * for any other reason (or vice versa). */
static bool
tryprop_root_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                bool discarded)
{
    if (n->a == NULL || ctype_of(n->a) != CT_ERRUNION) {
        return false;
    }
    if (eu_ok_is_none(n->a->rtype)) {
        /* a `None ! E` operand has no ok value. Discarded (a
         * bare statement, or a `return` whose own union it re-wraps) there
         * is nothing to bind; BOUND, the target would be a None local,
         * which no native position spells. */
        if (!discarded) {
            return CG_DECLINE(n, "the ok value of a `None ! E` `!` is bound "
                                 "to a name; a None local does not lower "
                                 "natively");
        }
    } else if (ctype_of(n) == CT_OTHER) {
        return false;
    }
    if (node_is_async_user_call(cg, mod, n->a)) {
        return call_to_async_ok(cg, mod, n->a);
    }
    /* a fallible PARK builtin (`sock_read(s, n) !`, a timed
     * accept, a `tls` row) — no plain C symbol; the async walker hoists it
     * into a temp at the statement's park point (tryprop_park_operand) and
     * the ordinary `!` lowering then reads the temp. Vetted by the SAME
     * shape rule its own LET binding and `match` subject use. */
    if (match_subject_park_hoist_ok(cg, mod, n->a)) {
        return true;
    }
    return native_expr_ok(cg, mod, n->a);
}

bool
native_tryprop_root_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    return tryprop_root_ok(cg, mod, n, /*discarded=*/false);
}

/* native_tryprop_root_ok for a root whose ok value is DISCARDED — a bare
 * `f() !` statement — or handed straight on by a `return f() !` (whose
 * ok-wrap copies the hoisted union's ok member): the two positions where a
 * `None ! E` operand (eu_ok_is_none) is admitted. Every other
 * rule is the bound root's, so the two can never drift. Readers: the
 * EXPR_STMT and RETURN arms of native_stmt_ok, stmt_is_async_call_root's
 * bare arm (codegen_classify_await.c) and the Domain body's bare-`!` arm
 * (codegen_gate_domain.c). */
bool
native_tryprop_discard_ok(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *n)
{
    return tryprop_root_ok(cg, mod, n, /*discarded=*/true);
}

/* A `T | None` conditional's @p arm: the None literal (a pointer payload's
 * NULL), or for a by-value payload what lower_optional_wrap spells -- the
 * absent record for a None or None-typed call, a T (or an int widening into
 * `float | None`) wrapped present. */
static bool
cond_arm_optional_ok(const velo_ast_node_t *cond, const velo_ast_node_t *arm)
{
    const struct velo_lang_type *t = tsubst_resolve(cond->rtype);
    if (t != NULL && t->nullable) {
        /* a pointer payload: None is its NULL; a None-typed call runs
         * first (lower_native_expr_to_t's `(call, NULL)`) */
        return arm->kind == VELO_AST_NONE ||
               (arm->kind == VELO_AST_CALL && expr_is_none_typed(arm));
    }
    if (ctype_of(cond) != CT_OPTIONAL || t == NULL || t->elem == NULL) {
        return false;
    }
    cg_ctype_t payload = ctype_of_type(t->elem);
    return arm->kind == VELO_AST_NONE ||
           (arm->rtype != NULL && arm->rtype->kind == VELO_LT_NONE) ||
           ctype_of(arm) == payload ||
           (payload == CT_FLOAT && arm->widen_float && ctype_of(arm) == CT_INT);
}

/* Does a conditional expression's @p arm lower into the whole expression's
 * ctype? The emitter's COND arm lowers each arm through lower_native_expr_to
 * at the conditional's ctype, so an arm is admitted when that seam spells it
 * in that ctype:
 * - the arm's own ctype equals the whole expression's;
 * - the expression is a float and the arm is an int the checker marked for
 *   int->float widening (cond_expr_join's mark_widen): C's usual
 *   arithmetic conversion of `?:`'s two arms is the same int64 -> double the
 *   VM does with its trailing I2F;
 * - the expression is a sum / protocol (the checker typed it from its
 *   expected type, cond_expected_type) and the arm is a STRUCT
 *   (the seam's {tag, obj} wrap) or the None literal (its None cell);
 * - the expression takes None and the arm is the None literal or a
 *   None-typed call (none_call_fills_slot: `(call, NULL)`);
 * - the expression is a `T | None` and the arm is None or a T
 *   (cond_arm_optional_ok).
 * Read by native_expr_ok's VELO_AST_COND arm for both arms. */
bool
cond_arm_ctype_ok(const cg_t *cg, const velo_ast_node_t *cond,
                  const velo_ast_node_t *arm)
{
    if (cond_arm_optional_ok(cond, arm)) {
        return true;
    }
    cg_ctype_t ct = ctype_of(cond);
    /* A function-typed arm must be the conditional's own signature
     * (fn_value_fits_slot): C's `?:` has no adapter either. */
    return (ctype_of(arm) == ct && fn_value_fits_slot(cg, cond->rtype, arm)) ||
           (ct == CT_FLOAT && arm->widen_float && ctype_of(arm) == CT_INT) ||
           (ct_is_cgproto(ct) && ctype_of(arm) == CT_STRUCT) ||
           (ct_slot_takes_none(ct) && arm->kind == VELO_AST_NONE) ||
           none_call_fills_slot(arm, ct);
}

/* the PARK under a whole-statement `!` — @p prop's operand when
 * it parks (a sync call to a parking velo task the sync-call-to-async ruling
 * admits, or a fallible park builtin match_subject_park_hoist_ok vets), else
 * NULL. Such an operand has no plain C symbol, so the async walker hoists it
 * into a temp first (emit_async_tryprop_hoist_open) and the `!` then
 * propagates from the temp. */
static const velo_ast_node_t *
tryprop_park_operand(const cg_t *cg, uint16_t mod, const velo_ast_node_t *prop)
{
    if (prop == NULL || prop->kind != VELO_AST_TRYPROP || prop->a == NULL ||
        ctype_of(prop->a) != CT_ERRUNION) {
        return NULL;
    }
    const velo_ast_node_t *p = prop->a;
    if (node_is_async_user_call(cg, mod, p)) {
        /* A complex `@extern` keeps its own binding-only rule. */
        if (node_is_complex_extern_call(cg, mod, p) || p->a == NULL ||
            p->a->text == NULL || p->a->text_len == 0 ||
            (p->a->kind != VELO_AST_IDENT && p->a->kind != VELO_AST_ATTR)) {
            return NULL;
        }
        return call_to_async_ok(cg, mod, p) ? p : NULL;
    }
    return match_subject_park_hoist_ok(cg, mod, p) ? p : NULL;
}

/* the whole-statement `!` of @p st whose operand PARKS
 * (tryprop_park_operand), in the five positions a walker hoists it from —
 * an `if`/`elif` CONDITION, a `return` VALUE, a LET init, a plain `=`
 * ASSIGN to a name, or a bare discarded statement — else NULL. THE ONE
 * POSITION RULE for every reader: the statement gates (native_stmt_ok's IF
 * arm, the IF/branch/Domain gates' TRYPROP and RETURN arms), the task-top and
 * Domain-body root terms (codegen.c), the park count (native_if_park_count,
 * native_block_park_count), the future collector (collect_spawn_futures) and
 * the emitters (emit_async_if, emit_async_branch, the task-top loop). */
const velo_ast_node_t *
stmt_tryprop_park_prop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (st == NULL) {
        return NULL;
    }
    const velo_ast_node_t *x = NULL;
    switch (st->kind) {
    case VELO_AST_IF:
    case VELO_AST_RETURN:
    case VELO_AST_EXPR_STMT:
        x = st->a;
        break;
    case VELO_AST_LET:
        x = st->b;
        break;
    case VELO_AST_ASSIGN:
        if (st->op == VELO_TOK_ASSIGN && st->a != NULL &&
            st->a->kind == VELO_AST_IDENT) {
            x = st->b;
        }
        break;
    default:
        break;
    }
    return tryprop_park_operand(cg, mod, x) != NULL ? x : NULL;
}

/* is @p e a LEAF a nested `!` may be hoisted past — a literal or
 * a plain name read? Evaluating either has no side effect and cannot fault,
 * and no call the hoisted `!` operand makes can rebind a caller's local, so
 * running the `!` first gives the VM's left-to-right answer. */
static bool
nested_tryprop_leaf_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *e)
{
    return e != NULL &&
           (e->kind == VELO_AST_INT || e->kind == VELO_AST_FLOAT ||
            e->kind == VELO_AST_IDENT) &&
           native_expr_ok(cg, mod, e);
}

/* Is @p e a pure STRING that may sit beside a hoisted `!` in a string `+`
 * (or an f-string's desugar): a string literal, a str-typed name, `str(leaf)`,
 * or a `+` of such? No side effect, cannot
 * fault (`format` is fallible, so it is only ever the path's own wrapper). */
static bool
nested_tryprop_str_leaf_ok(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *e)
{
    if (e == NULL) {
        return false;
    }
    if (e->kind == VELO_AST_STRING) {
        return true;
    }
    if (e->kind == VELO_AST_IDENT && ctype_of(e) == CT_STRING) {
        return nested_tryprop_leaf_ok(cg, mod, e); /* a name read */
    }
    if (e->kind == VELO_AST_CALL && call_is(e, VELO_AST_CALL_BUILTIN_STR)) {
        /* str() of a scalar runs no user code; of a struct it runs __str__,
         * which the VM would run BEFORE the hoisted `!` operand. */
        if (e->items.count != 1) {
            return false;
        }
        cg_ctype_t lt = ctype_of(e->items.items[0]);
        return (lt == CT_INT || lt == CT_FLOAT || lt == CT_BOOL ||
                lt == CT_STRING) &&
               nested_tryprop_leaf_ok(cg, mod, e->items.items[0]);
    }
    return e->kind == VELO_AST_BINARY && e->op == VELO_TOK_PLUS &&
           nested_tryprop_str_leaf_ok(cg, mod, e->a) &&
           nested_tryprop_str_leaf_ok(cg, mod, e->b);
}

/* Is @p e a read of a field of `self` -- `self.n`? In a method `self` is never
 * None (a None receiver faults at the call, before the body), so the read
 * cannot fault; it can be moved past a `!` only if nothing the `!` runs can
 * write the field (nested_tryprop_isolated). */
static bool
nested_tryprop_self_field(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *e)
{
    return e != NULL && e->kind == VELO_AST_ATTR && e->aux >= 0 &&
           e->a != NULL && e->a->kind == VELO_AST_IDENT &&
           e->a->text_len == 4 && memcmp(e->a->text, "self", 4) == 0 &&
           native_expr_ok(cg, mod, e);
}

/* Is every node of the pure scalar expression @p e a literal, a name or an
 * operator over them, of a scalar type (nothing that can reach a struct)? */
static bool
nested_tryprop_scalar_pure(const velo_ast_node_t *e)
{
    if (e == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of(e);
    if (ct != CT_INT && ct != CT_FLOAT && ct != CT_BOOL && ct != CT_STRING &&
        ct != CT_ENUM) {
        return false;
    }
    switch (e->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_IDENT:
        return true;
    case VELO_AST_BINARY:
        return nested_tryprop_scalar_pure(e->a) &&
               nested_tryprop_scalar_pure(e->b);
    case VELO_AST_UNARY:
        return nested_tryprop_scalar_pure(e->a);
    default:
        return false;
    }
}

/* Can the operand of the `!` @p p (a fallible call) write no field of `self`?
 * A DECLARED task (never a local function value, which could capture `self`)
 * called with scalar arguments reaches no struct: every struct is reached
 * through an argument, a capture or a field, and there are no mutable
 * globals. */
static bool
nested_tryprop_isolated(const velo_ast_node_t *p)
{
    if (p == NULL || p->kind != VELO_AST_CALL || p->a == NULL ||
        p->a->kind != VELO_AST_IDENT || p->aux != VELO_AST_CALL_USER_TASK) {
        return false;
    }
    for (size_t i = 0; i < p->items.count; i++) {
        if (!nested_tryprop_scalar_pure(p->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* The path below a nested `!`: @p e is the `!` itself, or an int/float
 * `+`/`-`/`*` (all three ctypes equal, so no widening) one of whose operands
 * is a leaf (nested_tryprop_leaf_ok) and the other continues the path; a
 * string `+` beside pure strings (nested_tryprop_str_leaf_ok) continues it
 * too. The `!`'s operand must be a NON-parking, fallible, native expression
 * (the parking forms are the async walker's root-only hoist). @p fstring_ok
 * (the print statement only) also walks an f-string's desugar: str()/format()
 * of the path. */
static const velo_ast_node_t *
nested_tryprop_walk(const cg_t *cg, uint16_t mod, const velo_ast_node_t *e,
                    bool fstring_ok)
{
    while (e != NULL) {
        if (e->kind == VELO_AST_TRYPROP) {
            const velo_ast_node_t *p = e->a;
            bool ok = p != NULL && ctype_of(p) == CT_ERRUNION &&
                      ct_is_native(ctype_of(e)) &&
                      !node_is_async_user_call(cg, mod, p) &&
                      !match_subject_park_hoist_ok(cg, mod, p) &&
                      native_expr_ok(cg, mod, p);
            return ok ? e : NULL;
        }
        cg_ctype_t ct = ctype_of(e);
        /* An f-string's desugar: `str(<path>)` / `format(<path>, "spec")` is
         * the string of the path's value, and a string `+` keeps the path in
         * one operand beside pure strings. */
        if (fstring_ok && ct == CT_STRING && e->kind == VELO_AST_CALL &&
            (call_is(e, VELO_AST_CALL_BUILTIN_STR) ||
             call_is(e, VELO_AST_CALL_BUILTIN_FORMAT)) &&
            e->items.count >= 1 &&
            (e->items.count == 1 ||
             (e->items.count == 2 &&
              e->items.items[1]->kind == VELO_AST_STRING))) {
            e = e->items.items[0];
            continue;
        }
        if (ct == CT_STRING && e->kind == VELO_AST_BINARY &&
            e->op == VELO_TOK_PLUS && e->a != NULL && e->b != NULL) {
            if (nested_tryprop_str_leaf_ok(cg, mod, e->a)) {
                e = e->b;
            } else if (nested_tryprop_str_leaf_ok(cg, mod, e->b)) {
                e = e->a;
            } else {
                return NULL;
            }
            continue;
        }
        if (e->kind != VELO_AST_BINARY ||
            (e->op != VELO_TOK_PLUS && e->op != VELO_TOK_MINUS &&
             e->op != VELO_TOK_STAR) ||
            (ct != CT_INT && ct != CT_FLOAT) || e->a == NULL || e->b == NULL ||
            ctype_of(e->a) != ct || ctype_of(e->b) != ct) {
            return NULL;
        }
        if (nested_tryprop_leaf_ok(cg, mod, e->a)) {
            e = e->b;
        } else if (nested_tryprop_leaf_ok(cg, mod, e->b)) {
            e = e->a;
        } else {
            return NULL;
        }
    }
    return NULL;
}

/* the ONE `!` of the print STATEMENT call @p call, when it
 * lowers -- else NULL. Every positional argument is either a leaf
 * (nested_tryprop_leaf_ok, or a string literal: no side effect, cannot fault)
 * or the single argument whose path nested_tryprop_walk admits (the `!`
 * itself, an int/float `+`/`-`/`*` over it, or -- the f-string desugar -- a
 * str()/format() of such a path inside a string `+` of pure strings), so
 * running the `!` first
 * gives the VM's left-to-right answer exactly as for a LET's value. A
 * keyword argument (`file=`) declines. A `self.field` argument is also
 * allowed, read before the `!` by the VM and after it here, so the `!` operand
 * must be a declared-task call over scalar arguments (nested_tryprop_isolated).
 * The renderability of every argument is
 * the statement gate's (print_args_ok's render_type_ok), not asked here. */
static const velo_ast_node_t *
print_nested_tryprop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    if (call == NULL || call->kind != VELO_AST_CALL ||
        !call_is_print(cg, mod, call)) {
        return NULL;
    }
    const velo_ast_node_t *found = NULL;
    bool self_field = false;
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *a = call->items.items[i];
        if (a->kind == VELO_AST_KWARG) {
            return NULL;
        }
        if (a->kind == VELO_AST_STRING || nested_tryprop_leaf_ok(cg, mod, a)) {
            continue;
        }
        if (nested_tryprop_self_field(cg, mod, a)) {
            self_field = true;
            continue;
        }
        const velo_ast_node_t *np = nested_tryprop_walk(cg, mod, a, true);
        if (np == NULL || found != NULL) {
            return NULL;
        }
        found = np;
    }
    /* A `self.field` sibling is read by the VM BEFORE the `!`'s operand runs
     * and by the hoisted order after it: the same value only when that
     * operand cannot write the field. */
    if (self_field && (found == NULL || !nested_tryprop_isolated(found->a))) {
        return NULL;
    }
    return found;
}

/* The ONE root `!` of the subscript store @p st (`xs[i] = g()!`,
 * `d[k()!] = 1`), else NULL: a plain `=` to a Dict, List or Array element whose
 * VALUE or KEY is a postfix `!`. The checker's value-first rewrite
 * (tc_order_value_first) has already put the value of any store with a
 * non-order-free target in a temporary, so a value `!` arrives only beside an
 * order-free target and a key `!` only beside a leaf or temporary value; a
 * store holding both is never seen here and declines. The VM reads the base
 * before the key, so a key `!` also needs a plain-name base (a place read that
 * can fault must not move after the `!`) and a single index (an Array's other
 * axes stay plain). The `!` is hoisted ahead of the store like a nested one
 * (stmt_nested_tryprop's readers) and the store reads its ok half. */
const velo_ast_node_t *
subscript_store_tryprop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (st == NULL || st->kind != VELO_AST_ASSIGN ||
        st->op != VELO_TOK_ASSIGN || st->a == NULL ||
        st->a->kind != VELO_AST_INDEX || st->a->a == NULL || st->a->b == NULL ||
        st->b == NULL || ctype_of(st->a->a) == CT_SHARED) {
        return NULL;
    }
    const velo_ast_node_t *val = st->b;
    const velo_ast_node_t *key = st->a->b;
    bool has_val = val->kind == VELO_AST_TRYPROP;
    bool has_key = key->kind == VELO_AST_TRYPROP;
    if (has_val == has_key) {
        return NULL;
    }
    if (has_val) {
        return nested_tryprop_walk(cg, mod, val, false);
    }
    if (st->a->items.count != 0 || st->a->a->kind != VELO_AST_IDENT ||
        !(val->kind == VELO_AST_STRING ||
          nested_tryprop_leaf_ok(cg, mod, val))) {
        return NULL;
    }
    return nested_tryprop_walk(cg, mod, key, false);
}

const velo_ast_node_t *
comp_elem_tryprop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *comp)
{
    if (comp == NULL || comp->a == NULL || comp->a->kind != VELO_AST_TRYPROP ||
        (comp->aux != VELO_AST_COMP_LIST && comp->aux != VELO_AST_COMP_SET)) {
        return NULL;
    }
    return nested_tryprop_walk(cg, mod, comp->a, false);
}

/* the ONE `!` NESTED inside the value of statement @p st, when it
 * lowers — else NULL. The positions: a `return` VALUE, a LET init, an
 * ASSIGN (`=`, `+=`, `-=`) to a plain name, a plain `=` to a field of a plain
 * name (`t.f = g()!`), a plain `=` to a subscript whose value or key is a root
 * `!` (subscript_store_tryprop), or one positional argument of a
 * print STATEMENT (print_nested_tryprop); the shape:
 * nested_tryprop_walk
 * (`f(n)! + 1`, `total + check(x)!`, `2 * (g()! - k)`). A `!` at the ROOT of
 * a `return` / LET / plain `=` to a NAME value is not this
 * (native_tryprop_root_ok's shapes); at the root of a `+=` / `-=` it is (`t +=
 * f(x)!` is `t = t + f(x)!`). The emitter hoists the `!` ahead of the statement
 * exactly like a root one (lower_eu_tryprop_preamble) and the value then reads
 * `velo__eu<k>. velo__ok` through the tryprop-subst seam, so the operand runs
 * FIRST — which is the VM's order only because every other operand is a leaf.
 *
 * Readers: native_stmt_ok's LET, ASSIGN, RETURN and print-statement arms
 * (admission), the park hoist (codegen_park_hoist.c, tryprop_lowers),
 * domain_branch_plain_stmt_ok (in a Domain body the `!` is the async
 * walker's edge, emit_async_nested_tryprop_open, which emits its joins) and
 * lower_native_stmt (the hoist, unless the walker already took it). */
const velo_ast_node_t *
stmt_nested_tryprop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (st == NULL) {
        return NULL;
    }
    const velo_ast_node_t *v = NULL;
    switch (st->kind) {
    case VELO_AST_EXPR_STMT:
        /* `print(m, f(x) !)` -- the `!` of ONE positional print
         * argument, the others leaves. */
        return print_nested_tryprop(cg, mod, st->a);
    case VELO_AST_RETURN:
        v = st->a;
        break;
    case VELO_AST_LET:
        v = st->b;
        break;
    case VELO_AST_ASSIGN:
        if (st->a != NULL && st->a->kind == VELO_AST_IDENT &&
            (st->op == VELO_TOK_ASSIGN || velo_token_is_augassign(st->op))) {
            v = st->b;
        }
        /* `t.f = g()!` -- a plain write to a field of a plain NAME: the
         * receiver read cannot fault or be rebound by the `!`'s operand, so
         * hoisting the `!` ahead of the store is the VM's order. The root `!`
         * is hoisted like a nested one and the store reads its ok half. */
        if (st->a != NULL && st->a->kind == VELO_AST_ATTR &&
            st->op == VELO_TOK_ASSIGN && st->a->aux >= 0 && st->a->a != NULL &&
            st->a->a->kind == VELO_AST_IDENT && st->b != NULL &&
            st->b->kind == VELO_AST_TRYPROP) {
            return nested_tryprop_walk(cg, mod, st->b, false);
        }
        /* `d[k] = g()!` / `d[k()!] = 1`. */
        if (st->a != NULL && st->a->kind == VELO_AST_INDEX) {
            return subscript_store_tryprop(cg, mod, st);
        }
        break;
    default:
        break;
    }
    /* A `!` at the ROOT of an augmented assignment (`t += f(x)!`) IS nested:
     * the statement is `t = t + f(x)!`, whose other operand is the target, a
     * leaf name. Only a plain `=`'s or a LET's root `!` is the root shape
     * (native_tryprop_root_ok). */
    bool aug = st->kind == VELO_AST_ASSIGN && st->op != VELO_TOK_ASSIGN;
    if (v == NULL || (v->kind == VELO_AST_TRYPROP && !aug)) {
        return NULL;
    }
    return nested_tryprop_walk(cg, mod, v, false);
}

/* True if @p ch, the CHANNEL operand of a channel park, may be emitted more
 * than once: a park re-reads it at the closed check, the fullness / try-recv
 * poll, the wake future and again on resume, so it must be free of side
 * effects and read the same cell every time. A plain NAME qualifies, and so
 * does a concrete struct-FIELD read over such an operand —
 * `self.ch`, `b.ch`, `self.box.ch`: a field load evaluates no user code, and
 * nothing can rebind the field between the reads (no user code of this task
 * runs between them, and no other task holds this task's struct except by a
 * borrow while this task is blocked on it, struct_param_cross_mode — a struct
 * otherwise crosses a spawn or a send as a COPY; only the Chan cell inside is
 * shared).
 * A call, an index or any other expression still declines (a side-effecting
 * `send(pick(b), x)` would run once per read: a DIVERGENCE, not a decline).
 *
 * `aux >= 0` is the resolved FIELD index (a negative aux is an enum- or
 * module-member tag, VELO_AST_ATTR_*, or reflection, never a struct field), and
 * expr_struct proves the base is a concrete struct (a module-dotted name has
 * none).
 *
 * A NAME never faults; a field read over a None struct does, and the park
 * emitters bail on it before any velo_chan_* call
 * (emit_chan_operand_fault_bail, codegen_async_census.c).
 *
 * Read by the three park admissions that re-emit the operand: the scalar
 * send arm of native_expr_ok and the by-reference send (both only under the
 * chan-cap latch, where a send parks), and recv_call_ok (recv and ask). */
bool
chan_park_operand_ok(const velo_ast_node_t *ch)
{
    while (ch != NULL && ch->kind == VELO_AST_ATTR && ch->aux >= 0 &&
           expr_struct(ch->a) != NULL) {
        ch = ch->a;
    }
    return ch != NULL && ch->kind == VELO_AST_IDENT;
}
