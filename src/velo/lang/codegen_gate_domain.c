/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's gates for the bodies of `with Domain()` (split from
 * codegen_gate_spawn.c; the family's overview is codegen_gate.c's header, the
 * cross-file seam codegen_gate_internal.h): the Domain body gates (await
 * shapes, the Domain `if`, the scope-binding rule, domain_branch_ok /
 * native_domain_ok) and classify_async_stmt, the one statement-shape
 * classifier every async/Domain walker consults. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_with_session */
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"    /* render_type_ok */
#include "velo/lang/codegen_feature_internal.h" /* await_is_fault_view */
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/exit_plan.h" /* the gate reads the plan */
#include "velo/lang/meta.h"      /* velo_lang_meta_is_coroutine_extern */
#include "velo/lang/native.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* velo_lang_type fields (VELO_LT_*) */

static bool await_value_ok(const cg_t *cg, const velo_ast_node_t *st,
                           cg_ctype_t at, const struct velo_lang_type *bind_t,
                           cg_ctype_t rct, const struct velo_lang_type *rt);
static bool fault_view_await_ok(const cg_t *cg, const velo_ast_node_t *st,
                                const velo_ast_node_t *rhs);

/* True if `with Domain() as d:` lowers natively: each statement in the block is
 * a `spawn` (bare, or bound to a future name), `x: int = await f`, or
 * a `select:` over spawned futures. A nested Domain / other work is
 * not supported yet (one nursery per owner task). */
/* `name: int = await <fut>` / `name: List[int] = await <fut>` / `name: <Struct>
 * = await <fut>` — a native int, a boundary-copyable List/Set/Dict, or a
 * boundary-copyable struct result from a spawned future held in a plain name
 * (a container / struct is deep-copied out of the child's arena into a region
 * the child owns and hands to the owner, adopted on await before the child
 * arena is freed, so the owner reads a private copy). */
static bool
domain_await_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                const char *nm, const velo_ast_node_t *rhs)
{
    /* A LET's st->a is its annotation and may be absent (`mut v = await f`):
     * the bind is then typed by the await's recorded type below,
     * exactly like the unannotated ASSIGN form. */
    if (nm == NULL || (st->a == NULL && st->kind != VELO_AST_LET) ||
        rhs->a == NULL) {
        return CG_DECLINE(st, "this `await` binding has no native shape");
    }
    /* The awaited future is either a bare-name future (the two-statement `f =
     * spawn X; name = await f`) or an INLINE spawn (`name = await (spawn X)`) —
     * the latter mints its future into a synthetic temp before the park, so the
     * spawn itself must be natively lowerable AND must produce a future. A
     * coroutine-extern spawn is fire-and-serve and mints NO future, so awaiting
     * it would park on an uninitialised handle; the checker already forbids
     * binding/awaiting one, but rejecting it here keeps this gate
     * self-sufficient rather than trusting that distant guard. Anything else
     * (awaiting a computed future expression) boxes. */
    if (rhs->a->kind == VELO_AST_SPAWN) {
        if (!native_spawn_ok(cg, mod, rhs->a) ||
            velo_lang_meta_is_coroutine_extern(
                spawn_target_decl(cg, mod, rhs->a))) {
            return CG_DECLINE(st,
                              "an inline `await (spawn ...)` needs a natively "
                              "lowerable spawn that mints a future");
        }
    } else if (rhs->a->kind != VELO_AST_IDENT) {
        return CG_DECLINE(st, "only a bare-name future or an inline spawn can "
                              "be awaited natively");
    }
    /* The awaited local's type: a LET's annotation (st->a is the type node), an
     * ASSIGN target's recorded type (`r = await h` — st->a is the IDENT `r`,
     * bound by an earlier statement), or — unannotated — the await's own
     * recorded type (below). Either way emit_async_await_park writes
     * the awaited value into the persisted local by name; the type-equality
     * guards below (ctype_of(rhs) == at) still hold for both, so an int child
     * awaited into a float target boxes just as a LET would. */
    cg_ctype_t at;
    const struct velo_lang_type *bind_t = NULL;
    if (st->kind == VELO_AST_LET && st->a != NULL) {
        at = annotation_ctype(cg, st->a);
        bind_t = st->a->rtype;
    } else if (st->kind == VELO_AST_LET) {
        at = CT_OTHER; /* unannotated: typed from the await below */
    } else if (st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
               st->a->kind == VELO_AST_IDENT) {
        at = ctype_of(st->a);
        bind_t = st->a->rtype;
    } else {
        return CG_DECLINE(st, "an `await` result must bind a plain name or an "
                              "annotated local");
    }
    /* AN UNANNOTATED BIND: `v = await f` (the
     * ASSIGN-defining target is always unstamped -- CT_OTHER, measured) or
     * `mut v = await f` (a LET with no annotation). The CHECKER typed the
     * local from this very statement, so the bind's type IS the await's
     * recorded type: read it off the await node instead of declining for a
     * missing annotation. The emitter already types the local the same way
     * (native_local_type reads the first binding, which is this statement),
     * so every arm below vets the checker's type against the boundary rules
     * exactly as it vets an annotated bind. A reassignment target is stamped
     * by its first binding, so CT_OTHER here means exactly "no annotation". */
    if (at == CT_OTHER) {
        at = ctype_of(rhs);
        bind_t = rhs->rtype;
    }
    if (await_is_fault_view(rhs)) {
        return fault_view_await_ok(cg, st, rhs);
    }
    return await_value_ok(cg, st, at, bind_t, ctype_of(rhs), rhs->rtype);
}

/* The result-crossing half of domain_await_ok: may an awaited value of
 * ctype @p rct (type @p rt) bind a local of ctype @p at (type @p bind_t)? */
static bool
await_value_ok(const cg_t *cg, const velo_ast_node_t *st, cg_ctype_t at,
               const struct velo_lang_type *bind_t, cg_ctype_t rct,
               const struct velo_lang_type *rt)
{
    /* A scalar (int/float/bool) or an enum result crosses by VALUE: the child's
     * velo__result and the owner's awaited local are both typed by the
     * return/annotation type, and the fulfill/get pair is a size-generic memcpy
     * (velo_promise_fulfill(&result, sizeof result) / velo_future_get(&name,
     * sizeof name)) — so no per-type emitter work, unlike a struct/container
     * which is deep-copied out of the freed child arena. The memcpy round-trips
     * BYTES with no conversion, so the child's result C-type (the awaited
     * value's resolved type, rct) must EQUAL the owner annotation:
     * velo permits one implicit int->float widen at the binding, and without
     * this guard an int child awaited into a `float` local would reinterpret
     * the int64 bits as a double (sizeof matches, so nothing else catches it).
     * Mismatch -> box (as before the widen). */
    if (ct_is_scalar(at) || at == CT_ENUM) {
        return rct == at;
    }
    /* A STRING result crosses by REFERENCE (its bytes live in the child arena),
     * so — like a struct/container — it is deep-copied (velo_cgstr_dup) into
     * the owner's result arena before the child arena is freed. rct
     * == at for parity with the scalar guard (a str has no implicit coercion,
     * so it is trivially satisfied — kept for uniformity). */
    if (at == CT_STRING) {
        return rct == at;
    }
    /* A FALLIBLE child's result (`T ! E`): the union crosses by reference
     * (the error half's obj — and a str or boundary-copyable struct ok
     * half — ride a child-minted region). Keyed on the RHS (the
     * await node's recorded union type): `T ! E` is unspellable as a LET
     * annotation, so the binding is always an unannotated one (the
     * ASSIGN-defining `r = await h` or the annotation-less LET `mut r =
     * await h`), and `at` was already set to rct by domain_await_ok. Admit iff
     * the ok half is one the crossing emitters render
     * (int/float/bool/str/struct — eu_cname_buf's set). */
    if (rct == CT_ERRUNION) {
        /* The binding's own `at` is not consulted: the target is always
         * unannotated here (its `at` is the rhs's, by the rule above),
         * and the CHECKER owns the target/rhs assignment rule; the emitter
         * types the local from its first binding (native_local_type), which IS
         * this statement. See the ERRUNION cell (codegen_cross.c). */
        cg_cross_ctx_t ectx = {.ct = CT_ERRUNION, .t = rt};
        cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_AWAIT_RESULT,
                                       CG_CROSS_ERRUNION, &ectx);
        if (cr.mode == CG_CROSS_MODE_DECLINE) {
            return CG_DECLINE(st, cr.reason);
        }
        return true;
    }
    /* A heterogeneous-tuple result crosses BY VALUE inside the payload (its
     * str positions re-minted into the child-owned region) — the eu shape.
     * Keyed on the RHS like the union: an annotated LET also carries the
     * annotation (at == CT_TUPLE), and the two must agree; an unannotated
     * bind (ASSIGN-defining, or a LET with no annotation) is typed by this
     * very statement, so domain_await_ok set its `at` to rct. */
    if (rct == CT_TUPLE) {
        /* The LET-annotation mismatch is a binding-form check, not a
         * crossing-shape one, so it stays here rather than in the table
         * cell (the TUPLE cell, codegen_cross.c, owns the two
         * shape-failure messages below it). */
        if (st->kind == VELO_AST_LET && at != CT_TUPLE) {
            return CG_DECLINE(st, "this tuple `await` result does not cross "
                                  "the task boundary");
        }
        cg_cross_ctx_t tctx = {.ct = CT_TUPLE, .t = rt};
        cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_AWAIT_RESULT,
                                       CG_CROSS_TUPLE, &tctx);
        if (cr.mode == CG_CROSS_MODE_DECLINE) {
            return CG_DECLINE(st, cr.reason);
        }
        return true;
    }
    /* NAMED ahead of the disjunction below (LG-S2/DEC-LG-8) — see the spawn-arg
     * funnel's identical check for why: ct_slot_storable now admits the
     * cgproto cell, so a List/Dict of sum/protocol result is ct_is_native and
     * would otherwise fall into the generic message just below with no way to
     * tell it apart from an ordinary non-crossing container. LG-S6 gave the
     * LIST axis a per-element velo_cgproto_copy dup (velo_cglist_proto_dup),
     * so it falls through to the disjunction below and is admitted there,
     * like any other boundary-copyable list; the DICT axis still has no
     * per-value dup (the RAW slot dup a boundary dict uses today would carry
     * a dangling cell pointer), so it stays declined here. Placed BEFORE the
     * disjunction's own two comments (not between them) so those still read
     * as describing the disjunction they sit on. */
    /* A SUM (CT_SUM) or PROTOCOL (CT_PROTOCOL) result crosses by REFERENCE too
     * — its {tag, obj} velo_cgproto's obj lives in the child arena — so it is
     * deep-copied (velo_cgproto_copy, tag-dispatch to the obj struct's
     * velo_cguser_<S>___I___copy) into a region the child owns and hands to the
     * owner (adopted on await), iff every obj struct that could sit behind it
     * is boundary-copyable.
     *
     * NAMED, to answer the same question native_select_ok's capture-boundary
     * arm answers. The two are the same class of failure — a result type that
     * cannot cross from child to owner — and one of them was silent, so the
     * two paths gave different answers for the same cause.
     *
     * the dict-of-sum/protocol pre-check and this whole
     * disjunction are now the E5 column of the crossing table
     * (codegen_cross.c's cross_await_result) — one admission call, decline
     * text unchanged (the funnel reason below fires whenever a cell has no
     * more specific one). */
    cg_cross_ctx_t fctx = {.ct = at, .t = bind_t};
    cg_cross_class_t fcls = cg_cross_classify(at, bind_t);
    cg_crossing_t cr =
        cg_crossing(cg, VELO_LANG_CROSS_AWAIT_RESULT, fcls, &fctx);
    if (cr.refused) {
        /* Checker twin: typecheck_expr.c spawn_result_ok + the AWAIT arm
         * (tc_type_cross_refused): a Chan / File / future result
         * is a type error at the spawn. A range / None result is not
         * refused (its cell SHARES): it declines below, by
         * capability. */
        return CG_CHECKER_BELT(st, "this `await` result type does not cross "
                                   "the task boundary (checker: a spawned "
                                   "result's REFUSE cell)");
    }
    if (cr.mode == CG_CROSS_MODE_DECLINE) {
        return CG_DECLINE(st, cr.reason != NULL
                                  ? cr.reason
                                  : "this `await` result type does not cross "
                                    "the task boundary");
    }
    return true;
}

/* `r = await h ! TaskFault`: the park reads the CHILD's own result exactly as
 * a plain await of it does (await_value_ok on the child's type) and wraps it
 * into the widened union, whose C name the fault arm needs too. A `None`
 * child has nothing to read: its ok half is the unit. */
static bool
fault_view_await_ok(const cg_t *cg, const velo_ast_node_t *st,
                    const velo_ast_node_t *rhs)
{
    const struct velo_lang_type *child = fault_view_child_type(rhs);
    const struct velo_lang_type *vt = tsubst_resolve(rhs->rtype);
    if (child == NULL || vt == NULL || vt->kind != VELO_LT_ERRUNION ||
        rhs->named_decl == NULL) {
        return CG_CHECKER_BELT(st, "an `await h ! TaskFault` without a typed "
                                   "future or the prelude's TaskFault "
                                   "(checker: await_fault_view)");
    }
    if (protocol_decl_of_type(child) != NULL &&
        program_has_refusal_capable(cg)) {
        return CG_DECLINE(st, "an `await h ! TaskFault` view of a protocol "
                              "result the child's copy may refuse");
    }
    char eun[CG_CNAME_BUF_MAX];
    if (!eu_cname_buf_sync_moved(cg, vt, eun, sizeof eun)) {
        return CG_DECLINE(st, "this `await h ! TaskFault` result's error "
                              "union does not cross the task boundary");
    }
    if (fault_view_ok_is_unit(rhs, vt)) {
        return true;
    }
    cg_ctype_t cct = ctype_of_type(child);
    return await_value_ok(cg, st, cct, child, cct, child);
}

/* A COMPOUND-assign await `target += await X` / `-=` in a Domain body: the
 * await result is added to / subtracted from an existing NUMERIC local. The
 * awaited future is a bare-name future or an inline spawn (same as
 * domain_await_ok), and — because the result goes through a transient temp and
 * the op is arithmetic — both target and result must be int or float. `bool` is
 * deliberately EXCLUDED: the VM promotes `bool += bool` to an INT result while
 * a native `_Bool += _Bool` stays bool, so lowering it would DIVERGE (the
 * checker refuses a bool target's int sum; the exclusion
 * stays as the belt). Emitted by
 * emit_async_compound_await; the result temp needs no persistence (read after
 * the park, applied immediately), so only an inline spawn's future is
 * persisted.
 */
static bool
ct_is_arith(cg_ctype_t ct)
{
    return ct == CT_INT || ct == CT_FLOAT;
}

static bool
domain_compound_await_ok(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *st)
{
    const velo_ast_node_t *target = NULL;
    const velo_ast_node_t *await_node = NULL;
    if (!compound_await_decode(st, &target, &await_node) ||
        await_node->a == NULL) {
        return CG_DECLINE(st, "this compound `await` has no native shape");
    }
    const velo_ast_node_t *fo = await_node->a;
    if (fo->kind == VELO_AST_SPAWN) {
        if (!native_spawn_ok(cg, mod, fo) ||
            velo_lang_meta_is_coroutine_extern(
                spawn_target_decl(cg, mod, fo))) {
            return CG_DECLINE(st,
                              "an inline `await (spawn ...)` needs a natively "
                              "lowerable spawn that mints a future");
        }
    } else if (fo->kind != VELO_AST_IDENT) {
        return CG_DECLINE(st, "only a bare-name future or an inline spawn can "
                              "be awaited natively");
    }
    return native_expr_ok(cg, mod, target) && ct_is_arith(ctype_of(target)) &&
           ct_is_arith(ctype_of(await_node));
}

/* Is this await-EXPRESSION statement admissible (the widening past the
 * plain-binding and compound roots — `r = r + await h`, `match await h:`,
 * and the MULTI form `r = await a + await b` up to VELO_CG_MAX_EXPR_AWAITS,
 * whose earlier reads persist in the task struct's velo__xaw_slots)? The
 * lowering parks on every future FIRST (in source order — the VM's) and
 * evaluates the surrounding expression after, where the VM parks
 * mid-expression — so admissibility is exactly park-order insensitivity of
 * everything around the awaits (see expr_park_order_insensitive for why
 * idents/literals/scalar operators are the safe set), plus the per-await
 * constraints: a NAMED future (no inline spawn — it would add the mint to a
 * shape whose point is the read), a scalar result (velo_future_get into a
 * transient; a by-ref result needs region adoption, the recorded next
 * widening; ENUM is refused with its own row — the transient's C type
 * cannot be spelled without the decl this path does not resolve, review-
 * measured as an internal failure with NO decline line when it was
 * admitted), and NO future awaited twice in one expression. That last rule
 * is honest CONSERVATISM, not a divergence fence: expression-position
 * awaits are not in the recycle census today, and a review PLANT measured
 * the dup shape lowering and agreeing with the VM when this check was
 * neutered — the rule is kept because the mint lifecycle (one await per
 * mint) may change under it, and a decline is safe where a later silent
 * divergence is not. A MATCH additionally requires PARK-free arm bodies —
 * once the subject await(s) resolve there is no further park slot to spend
 * here, so a spawn/await/sleep/etc. buried in an arm still declines. An
 * escape (`return`/`fail`/`!`) or a loop break/continue is admitted since
 * the whole match now routes through the ASYNC walker
 * (emit_async_match), with the awaited value substituted in for the AWAIT
 * subject exactly as the sync form was, so domain_branch_ok is the correct
 * admission test for each arm body — the same one every other Domain-valid
 * arm/branch body is vetted by. node_count_escape_joins /
 * node_count_domain_loop_escapes need no change: they already walk the
 * whole Domain body generically (any RETURN/FAIL/TRYPROP or loop-crossing
 * break/continue, wherever it sits), and their count was exact only because
 * every escape they could not reach was gate-declined — this arm being one
 * such decliner until now. Arm PATTERN admissibility is left to
 * lower_native_match's own loud cg_fail (a clean refusal, not a crash);
 * stated so the gate/emitter split is a decision, not a drift. */
static bool
domain_await_expr_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (!stmt_await_expr_decode(st)) {
        return CG_DECLINE(st, "this await expression has no native shape");
    }
    const velo_ast_node_t *expr = stmt_await_expr_of(st);
    const velo_ast_node_t *aws[VELO_CG_MAX_EXPR_AWAITS];
    int naw = node_collect_awaits(expr, aws, VELO_CG_MAX_EXPR_AWAITS);
    if (!await_expr_count_ok(naw)) {
        return CG_DECLINE(st, "await-in-expression: more awaits in one "
                              "expression than the persisted-slot ceiling "
                              "(VELO_CG_MAX_EXPR_AWAITS)");
    }
    for (int i = 0; i < naw; i++) {
        const velo_ast_node_t *a = aws[i];
        if (!await_names_future(a)) {
            return CG_DECLINE(st,
                              "await-in-expression: only a bare-name future "
                              "can be awaited mid-expression");
        }
        cg_ctype_t at = ctype_of(a);
        if (at == CT_ENUM) {
            /* Admitting CT_ENUM here was measured (review) as an INTERNAL
             * failure with no decline line: the transient's C type is spelled
             * via cx_emit_native_type with no decl, whose CT_ENUM arm needs
             * one. A named refusal until the decl is resolved through this
             * path. */
            return CG_DECLINE(st, "await-in-expression: an enum await result "
                                  "cannot yet be typed in expression position "
                                  "(the transient needs the enum's decl)");
        }
        if (!ct_is_scalar(at)) {
            return CG_DECLINE(st, "await-in-expression: the awaited result "
                                  "must be scalar (a by-ref result needs "
                                  "region adoption)");
        }
        /* ONE AWAIT PER MINT, enforced as CONSERVATISM (see the function
         * doc): expression-position awaits are not in the recycle census
         * today, and a review plant measured the dup shape agreeing with
         * the VM when this was neutered — but the recorded mint rule says
         * a future is consumed by its await, and a decline survives a
         * lifecycle change where a silent second-get divergence would
         * not. */
        for (int j = 0; j < i; j++) {
            if (aws[j]->a->text_len == a->a->text_len &&
                memcmp(aws[j]->a->text, a->a->text, a->a->text_len) == 0) {
                return CG_DECLINE(st, "await-in-expression: one future may "
                                      "be awaited once per expression "
                                      "(the one-await-per-mint rule; "
                                      "conservative — see the gate doc)");
            }
        }
    }
    if (!expr_park_order_insensitive(expr)) {
        return CG_DECLINE(st, "await-in-expression: the surrounding "
                              "expression is not park-order-insensitive "
                              "(idents, literals and scalar operators only — "
                              "the park reorders everything else against the "
                              "VM)");
    }
    if (st->kind == VELO_AST_MATCH) {
        for (size_t i = 0; i < st->items.count; i++) {
            const velo_ast_node_t *arm = st->items.items[i];
            if (arm->c == NULL || node_has_async_or_call(cg, mod, arm->c)) {
                return CG_DECLINE(st, "await-in-expression: a match on an "
                                      "await needs park-free arms");
            }
            /* an escape or a loop break/continue buried in the
             * arm is fine now — emit_async_await_expr_stmt lowers this MATCH
             * through emit_async_match (the same walker an ordinary
             * park-bearing match's arms already go through), which threads
             * the enclosing loop's context and emits the Domain's
             * drain-join before any exit edge. domain_branch_ok is exactly
             * that walker's own admission test. */
            if (!domain_branch_ok(cg, mod, arm->c)) {
                return false;
            }
        }
        return true;
    }
    if (st->kind == VELO_AST_EXPR_STMT) {
        /* A print(): every argument renders, and one with no await lowers
         * on its own (an await is read into its transient first); the
         * await-free twin of print_args_ok, whose keyword and None arms
         * park_order_visit already refuses here. */
        for (size_t i = 0; i < expr->items.count; i++) {
            const velo_ast_node_t *pa = expr->items.items[i];
            if (!render_type_ok(cg, ctype_of(pa), pa->rtype, pa) ||
                (!expr_holds_await(pa) && !native_expr_ok(cg, mod, pa))) {
                return CG_DECLINE(st, "await-in-expression: a print() "
                                      "argument does not render natively");
            }
        }
        return true;
    }
    if (st->kind == VELO_AST_ASSIGN &&
        (st->op != VELO_TOK_ASSIGN || st->a == NULL ||
         st->a->kind != VELO_AST_IDENT)) {
        return CG_DECLINE(st, "await-in-expression: only a plain `=` to a "
                              "bare name");
    }
    return true;
}

/* A park-bearing `if`/`elif`/`else` inside a Domain block: branches
 * domain-valid (domain_branch_ok), condition a native BOOL. Emitted as the same
 * manual-goto machine as native_async_if_ok, but its branch leaf set includes
 * await/spawn. */
static bool
native_domain_if_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* domain_branch_ok reports its own refusal (statement and line), so only
     * the CONDITION is named here — otherwise a bad statement in the body
     * prints this line on top of the specific one. */
    if (!domain_branch_ok(cg, mod, n->b)) {
        return false;
    }
    if (n->kind == VELO_AST_IF && ctype_of(n->a) != CT_BOOL) {
        /* Checker twin: typecheck_expr.c:311 require_bool_cond. */
        return CG_CHECKER_BELT(n, "an `if` in a Domain body has a non-bool "
                                  "condition (checker: require_bool_cond)");
    }
    if (n->kind != VELO_AST_IF || (!hoisted_async_call_ok(cg, mod, n) &&
                                   stmt_tryprop_park_prop(cg, mod, n) == NULL &&
                                   !native_expr_ok(cg, mod, n->a))) {
        return CG_DECLINE(n, "an `if` in a Domain body needs a native bool "
                             "condition");
    }
    if (n->c == NULL) {
        return true;
    }
    return n->c->kind == VELO_AST_IF ? native_domain_if_ok(cg, mod, n->c)
                                     : domain_branch_ok(cg, mod, n->c);
}

/* A `<name> [op]= <fd-park-call>` binding (a LET, or a plain ASSIGN to an
 * IDENT) whose whole right-hand side is an fd-park expression
 * (`accept`/`sock_recv`/`sock_read`/`sock_write`/`connect`,
 * node_is_socket_park; or one of the five `tls` bespoke operations), or a
 * bare `sock_send` statement (its None binds nothing;
 * socket_park_bind_call names the call either way) -- the
 * socket twin of stmt_is_recv_bind's channel-recv shape test, factored out
 * because domain_branch_ok and async_branch_ok each need to recognise EXACTLY
 * this shape to admit it (both are vetting the same emit_async_branch
 * socket-park arm, codegen_async_branch.c, which carries no in_domain guard of
 * its own) and must not keep two verbatim copies of the test. READERS:
 * domain_branch_ok (a bare `c: Socket = accept(s)` directly in a Domain body),
 * async_branch_ok (the same shape in an `if`/loop branch elsewhere) -- both
 * ONLY through classify_async_stmt; and emit_native_async_run's own top-level
 * statement walk (codegen_async_run.c), which also switches over
 * classify_async_stmt -- its emit_top_socket_park_bind re-asks this predicate
 * only for its three-way sub-dispatch.
 *
 * The TLS half is the AUTHORITATIVE tls_park_kind_of, not a bare-name test:
 * a bare-name form under-classifies a renamed binding, so the LET bind would
 * never reach CG_STMT_SOCKET_PARK_BIND and be admitted as an ordinary call.
 * native_block_park_count would then reserve it ZERO resume states while the
 * emitter's OWN authoritative re-check (CG_STMT_SOCKET_PARK_BIND's dispatch,
 * codegen_async_run.c) still recognises the park and emits its resume label: a
 * resume state the counter never budgeted, caught as
 * `emit_native_async_run`'s `state_drift` assert. This predicate and
 * tls_park_kind_of (codegen_classify.c) must therefore agree.
 * node_is_socket_park stays syntactic: it answers for ambient compiler
 * BUILTINS the checker tags by call kind, which a user
 * program cannot rebind under a different name the way a `@native` row's
 * `name=` can -- there is no renaming hole on that half to close. */
bool
stmt_is_socket_park_bind(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *st)
{
    if (st->kind == VELO_AST_EXPR_STMT) {
        return st->a != NULL && node_is_sock_send_call(st->a);
    }
    return (st->kind == VELO_AST_LET || st->kind == VELO_AST_ASSIGN) &&
           (node_is_socket_park(st->b) ||
            tls_park_kind_of(cg, mod, st->b) != VELO_NAT_PARK_NONE);
}

/* The park call of a stmt_is_socket_park_bind statement: the bound right-hand
 * side, or a bare `sock_send` statement's own call. */
const velo_ast_node_t *
socket_park_bind_call(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_EXPR_STMT ? st->a : st->b;
}

/* The statement-position AST kinds this backend's async/Domain walkers are
 * known to reach, for classify_async_stmt's own internal-error guard below.
 * NOT every legal Velo statement kind: a `@if`/`@for`/`@quote` meta node is
 * folded away by the front end before any backend ever sees one (meta.c's
 * own doc, CLAUDE.md). `yield` IS here: a lazy / eager generator body lowers
 * through its own gate (native_gen_body_ok_r), but a SPAWNED generator's body
 * (the async collect form) reaches classify_async_stmt, where a `yield` is
 * CG_STMT_PLAIN, lowered by lower_native_stmt's YIELD arm. Grow
 * this list, not a silent fallback, the day a meta node stops being folded
 * away, or the day a new statement-position construct is added to the
 * grammar. */
static bool
stmt_kind_is_known_statement(velo_ast_kind_t kind)
{
    switch (kind) {
    case VELO_AST_PASS:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
    case VELO_AST_SLEEP:
    case VELO_AST_CANCEL:
    case VELO_AST_RETURN:
    case VELO_AST_WITH:
    case VELO_AST_BLOCK:
    case VELO_AST_FAIL:
    case VELO_AST_TRYPROP:
    case VELO_AST_SELECT:
    case VELO_AST_IF:
    case VELO_AST_MATCH:
    case VELO_AST_WHILE:
    case VELO_AST_FOR:
    case VELO_AST_LET:
    case VELO_AST_ASSIGN:
    case VELO_AST_EXPR_STMT:
    case VELO_AST_DEFER:
    case VELO_AST_RAISE:
    case VELO_AST_DEL: /* plain; a parking key is native_stmt_ok's decline */
    case VELO_AST_TRANSACTION: /* plain: its body never parks */
    /* A spawned generator's top-level `yield` (see the doc above): left
     * out, it tripped the assert below. */
    case VELO_AST_YIELD:
        return true;
    default:
        return false;
    }
}

/* See cg_stmt_shape_t's own doc (codegen_gate_internal.h) for what
 * this answers and does not answer. The sequence below IS
 * domain_branch_ok's own dispatch order (the superset of every shape any
 * consumer needs) with the ADMISSION calls stripped out -- each test here
 * decides only "is this the shape", never "does it lower". Kept in that
 * exact order because the three loop shapes are NOT mutually exclusive by
 * their own tests alone (a coop loop's test does not exclude a recv-first
 * body; a recv-loop's test does not exclude `flag`) and rely on trying
 * CG_STMT_LOOP_COOP, then CG_STMT_LOOP_RECV, then CG_STMT_LOOP_PARK in that
 * order -- every other test's AST-kind precondition is disjoint from every
 * other's, so its position is not load-bearing, but is kept aligned with
 * domain_branch_ok's for a reader comparing the two. */
cg_stmt_shape_t
classify_async_stmt(const cg_t *cg, uint16_t mod, const velo_ast_node_t *stmt)
{
    if (stmt->kind == VELO_AST_PASS) {
        return CG_STMT_PASS;
    }
    if (stmt->kind == VELO_AST_BREAK || stmt->kind == VELO_AST_CONTINUE) {
        return CG_STMT_BREAK_CONTINUE;
    }
    if (stmt->kind == VELO_AST_SLEEP) {
        return CG_STMT_SLEEP;
    }
    if (stmt->kind == VELO_AST_CANCEL) {
        return CG_STMT_CANCEL;
    }
    if (stmt->kind == VELO_AST_RETURN) {
        return CG_STMT_RETURN;
    }
    if (stmt->kind == VELO_AST_WITH) {
        return CG_STMT_WITH_DOMAIN;
    }
    if (stmt->kind == VELO_AST_BLOCK) {
        return CG_STMT_BLOCK;
    }
    if (stmt->kind == VELO_AST_FAIL) {
        return CG_STMT_FAIL;
    }
    if (stmt_offload_call(cg, stmt) != NULL) {
        /* Ahead of the `!` root: `f = open(p) !` at a FILE PARK SITE parks
         * on its job, then lowers as a sync `!` over the finish. */
        return CG_STMT_IO_PARK;
    }
    if (stmt_served_call(stmt) != NULL) {
        return CG_STMT_SERVED_PARK;
    }
    if (stmt->kind == VELO_AST_TRYPROP ||
        (stmt->kind == VELO_AST_EXPR_STMT && stmt->a != NULL &&
         stmt->a->kind == VELO_AST_TRYPROP) ||
        ((stmt->kind == VELO_AST_LET ||
          (stmt->kind == VELO_AST_ASSIGN && stmt->op == VELO_TOK_ASSIGN &&
           stmt->a != NULL && stmt->a->kind == VELO_AST_IDENT)) &&
         stmt->b != NULL && stmt->b->kind == VELO_AST_TRYPROP)) {
        /* A field store `t.f = g()!` is NOT a root: it binds no name, and its
         * `!` is stmt_nested_tryprop's (the plain arm's edge). */
        return CG_STMT_TRYPROP_ROOT;
    }
    if (stmt->kind == VELO_AST_SELECT) {
        return CG_STMT_SELECT;
    }
    if (stmt->kind == VELO_AST_IF) {
        return CG_STMT_IF;
    }
    if (stmt_await_expr_decode(stmt)) {
        return CG_STMT_AWAIT_EXPR;
    }
    if (stmt->kind == VELO_AST_MATCH) {
        return CG_STMT_MATCH;
    }
    if ((stmt->kind == VELO_AST_WHILE || stmt->kind == VELO_AST_FOR) &&
        stmt->flag) {
        return CG_STMT_LOOP_COOP;
    }
    /* only a recv-first loop the recv-loop emitter can lower;
     * one whose tail parks falls to CG_STMT_LOOP_PARK below. */
    if (while_lowers_as_recv_loop(cg, mod, stmt)) {
        return CG_STMT_LOOP_RECV;
    }
    /* a PARK-FREE loop a labelled jump leaves is resumable too
     * (loop_lowers_resumable) — lowered by the sync emitter, that jump's
     * goto-machine target is invisible to its loop chain, so --emit-c
     * hard-failed on a checked program. As a resumable loop it rides the
     * walker's own break/continue arm: defers, joins, rewinds, goto. So is
     * one holding a `d.cancel()`, which only the walker's CANCEL arm lowers,
     * and one holding an escape whose exit owes a Domain join (a park). */
    if ((stmt->kind == VELO_AST_WHILE || stmt->kind == VELO_AST_FOR) &&
        !stmt->flag && loop_lowers_resumable(cg, mod, stmt)) {
        return CG_STMT_LOOP_PARK;
    }
    if (stmt_is_socket_park_bind(cg, mod, stmt)) {
        return CG_STMT_SOCKET_PARK_BIND;
    }
    {
        const velo_ast_node_t *ct = NULL;
        const velo_ast_node_t *ca = NULL;
        if (compound_await_decode(stmt, &ct, &ca)) {
            return CG_STMT_COMPOUND_AWAIT;
        }
    }
    {
        const char *nm;
        uint32_t nl;
        const velo_ast_node_t *rhs = NULL;
        if (async_stmt_binding(stmt, &nm, &nl, &rhs) && rhs != NULL) {
            if (rhs->kind == VELO_AST_SPAWN) {
                return CG_STMT_SPAWN_BIND;
            }
            if (rhs->kind == VELO_AST_AWAIT) {
                return CG_STMT_AWAIT_BIND;
            }
            if ((stmt->kind == VELO_AST_LET || stmt->kind == VELO_AST_ASSIGN) &&
                node_is_async_user_call(cg, mod, rhs)) {
                return CG_STMT_ASYNC_CALL_BIND;
            }
        }
    }
    if (stmt_is_recv_bind(stmt)) {
        return CG_STMT_RECV_BIND;
    }
    if (stmt_is_recv_discard(stmt)) {
        return CG_STMT_RECV_DISCARD;
    }
    if (stmt_is_complex_none_call(cg, mod, stmt)) {
        return CG_STMT_COMPLEX_NONE_CALL;
    }
    if (stmt->kind == VELO_AST_EXPR_STMT &&
        hoisted_async_call_ok(cg, mod, stmt)) {
        return CG_STMT_HOISTED_CALL_DISCARD;
    }
    if (stmt_is_chan_send(stmt)) {
        return CG_STMT_CHAN_SEND;
    }
    if (stmt_is_io_park(cg, mod, stmt)) {
        return CG_STMT_IO_PARK;
    }
    if (stmt_is_chan_close(stmt)) {
        return CG_STMT_CHAN_CLOSE;
    }
    if (stmt_is_chan_reply(stmt)) {
        return CG_STMT_CHAN_REPLY;
    }
    /* Every remaining statement kind this backend's async/Domain walkers
     * actually see falls to CG_STMT_PLAIN -- an ordinary native statement (a
     * plain LET/ASSIGN, a park-free loop, DEFER, RAISE, a bare EXPR_STMT
     * call, …), left to the caller's own native_stmt_ok /
     * node_has_async(_or_call) / stmt_has_joining_escape fallback to admit or
     * decline. A kind that is NOT one of those -- this backend has never been
     * taught it appears in statement position at all -- is instead an
     * internal error: silently returning CG_STMT_PLAIN for it would let a
     * brand-new statement-position construct sail through every walker's
     * generic fallback with no one ever having decided whether that is safe.
     * ASSERT FIRST, ON A SAVED PREDICATE (CLAUDE.md's park-count rule):
     * written as `cg_fail(); assert(...)` the assert would be dead, since
     * cg_fail sets cg->failed and satisfies this predicate's own first
     * disjunct. */
    bool unknown_kind =
        !cg->failed && !stmt_kind_is_known_statement(stmt->kind);
    assert(!unknown_kind);
    if (unknown_kind) {
        cg_fail_const(cg, stmt, VELO_CG_UNSUPPORTED,
                      "internal: classify_async_stmt does not recognise this "
                      "statement kind");
    }
    return CG_STMT_PLAIN;
}

/* A block inside a `with Domain()`. Each statement is one of:
 *   - `spawn` / `await` / bare `spawn` (native_spawn_ok / domain_await_ok),
 *     or a compound `t += await X` (domain_compound_await_ok);
 *   - a `select`;
 *   - a `sleep` park;
 *   - a channel `send`, or a STANDALONE `recv` bind (recv_bind_ok) — both
 *     parks in their own right;
 *   - a bare channel `close` statement (stmt_is_chan_close) — the
 *     one channel op admitted here that is NOT a park: node_has_async_impl
 *     still counts it as an async construct (so a task whose only async use
 *     is a close still gets the state-machine lowering), which is exactly
 *     why it needs its own arm rather than falling to the generic
 *     native_stmt_ok pass below — that pass would ADMIT it (an ordinary
 *     native_expr_ok call) and then the node_has_async_or_call check right
 *     after would decline it as "a park with no walker arm", which is false
 *     for a close;
 *   - a bare socket-park LET/ASSIGN (`c = accept(s)` / `msg = sock_recv(c)` /
 *     `chunk = sock_read(c, n)`, stmt_is_socket_park_bind) — the twin of
 *     async_branch_ok's own arm (missing here until now,
 *     which is exactly why `with Domain(): c: Socket = accept(s); spawn
 *     handle(c) inside d` — the accept-loop-per-Domain S5 shape — declined);
 *   - a park-bearing `if` (native_domain_if_ok) or `match`
 *     (native_async_match_ok), each recursing with arms DOMAIN-valid so a
 *     spawn / await / recv inside one lowers against the nursery;
 *   - a coop or plain park-bearing loop (their own gates, bodies
 *     domain-valid);
 *   - a desugared BLOCK spliced in as its own statement — the
 *     with-file desugar (parse_with_file's `{ name = resource; defer:
 *     close(name); <body...> }`) and, IDENTICALLY, the destructuring-unpack
 *     desugar (desugar_unpack's `{ tmp = rhs; a = tmp[0]; ... }`,
 *     parser.c), recursing straight back into THIS function: a BLOCK is
 *     just another sequence of Domain-valid statements, so whatever it
 *     hides (most commonly a LET's own TRYPROP-root, `open(...)!` or an
 *     unpack's fallible rhs) gets exactly the arm it would get one level
 *     up, instead of being read as one opaque statement whose buried
 *     escape has "no walker arm";
 *   - a `pass`, or an ordinary native statement.
 * With NO nested Domain and no ESCAPE — `return`, `fail` or `!` would skip
 * the drain-join (a native decline; the VM joins at the edge instead).
 *
 * Admits EXACTLY what emit_async_branch lowers for a Domain body — and that
 * equivalence is the thing to re-check when adding an arm, not this list.
 * Every widening here also changes what the gates DELEGATING to this one
 * accept (native_domain_if_ok, native_park_loop_ok / the coop gates with
 * in_domain, native_async_match_ok's arms, native_domain_ok), so a new arm
 * must be checked against each of their emitters too: a standalone recv
 * reaches native_park_loop_ok that way and would mis-route into a
 * sync-lowered loop tail.
 */

/* domain_branch_ok's CG_STMT_PLAIN (and CG_STMT_BREAK_CONTINUE, and a
 * park-free CG_STMT_IF) admission: an ordinary native statement (incl. a
 * park-free if / loop, or a bare break/continue). A loop or if that
 * CONTAINS an await/sleep park has node_has_async and is not a vetted shape
 * here, so it boxes (a later increment). A `return` ANYWHERE inside (e.g. a
 * park-free `if c: return 99`) would skip the drain-join and orphan
 * children — DECLINE it (select arms inherit this same guard through
 * domain_branch_ok). (The VM emits the block's join at each escape edge
 * instead, so such a program lowers there.)
 *
 * node_has_ESCAPE, which is `return` / `fail` / `!` together, because what
 * this line rejects is not a KIND — it is an escape the async WALKER never
 * gets between. All three lower fine where the walker sees the statement
 * and can emit the block's defers and join around it (emit_async_branch's
 * RETURN and FAIL arms); all three orphan the children when the SYNC
 * lowerer emits them whole and jumps.
 *
 * So the shapes that arrive HERE rather than at those arms are exactly the
 * buried ones — `if c: fail E()`, `if c: return 99` — plus `x: T = f() !`,
 * a LET whose rhs is the TRYPROP, which has no walker arm at all yet
 *.
 *
 * THREE CAUSES, THREE ANSWERS. Collapsed into one `return false` these were
 * indistinguishable in the trace, and the two BURIED ones are exactly the
 * shapes the comment above says arrive here — the ones a reader cannot
 * spot by looking at the statement, because the park or the escape is
 * nested inside it. The native_stmt_ok arms that carry their own message
 * report first; for the several that still return a bare false (EXPR_STMT,
 * RETURN, FAIL, ASSIGN, IF, WHILE, YIELD), this line-bearing generic is the
 * Domain-side mirror of native_block_ok's — the gap the previous version of
 * this comment recorded, closed by XG3: the trace now reaches the failing
 * STATEMENT's line inside a Domain body instead of stopping at the `with`.
 *
 * factored out of domain_branch_ok's own loop so a park-free
 * `if` (CG_STMT_IF) and a bare break/continue (CG_STMT_BREAK_CONTINUE) can
 * share it explicitly instead of a `goto` into the middle of a switch. */
static bool
domain_branch_plain_stmt_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *st)
{
    if (!native_stmt_ok(cg, mod, st)) {
        return CG_DECLINE(st, "this Domain-body statement does not lower "
                              "natively");
    }
    if (node_has_async_or_call(cg, mod, st)) {
        return CG_DECLINE(st, "a park buried inside this statement has no "
                              "walker arm in a Domain body");
    }
    /* a buried `return` / `fail` / `!` the exit plan says
     * LEAVES the Domain owes its join, a park only the walker can emit. A
     * park-free `if` / `match` holding one is walked (stmt_has_joining_
     * escape routes it in domain_branch_ok and emit_async_branch), and so is
     * a loop that can lower resumably (loop_lowers_resumable); what still
     * arrives here is a statement the walker hands whole to the sync
     * lowerer — a `for` over an iterable no resumable arm takes. An escape
     * the plan has no entry for counts as leaving. The statement's own
     * nested `!` (stmt_nested_tryprop: `t += f(x)!`) is the walker's edge
     * (emit_async_nested_tryprop_open); every other operand of such a
     * statement is a leaf, so only that `!`'s operand can hold another
     * escape. */
    const velo_ast_node_t *np = stmt_nested_tryprop(cg, mod, st);
    if (stmt_has_joining_escape(cg, np != NULL ? np->a : st)) {
        return CG_DECLINE(st, "the exit plan has an escape buried in this "
                              "statement that leaves the Domain: its join is "
                              "a park the sync-lowered statement cannot host "
                              "(only a walked `if` / `match` threads one)");
    }
    /* a labelled jump from this sync-lowered statement into
     * the walker's loops is the sync lowerer's goto (lower_walker_outer_
     * jump); one that also leaves a Domain owes that Domain's join. */
    if (sync_region_jump_owes_join(cg, st)) {
        return CG_DECLINE(st, "the exit plan has a labelled break/continue "
                              "leaving this sync-lowered statement and a "
                              "`with Domain()`: the join it owes is a park "
                              "the sync lowering cannot host");
    }
    return true;
}

static velo_ast_visit_t
cancel_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->kind == VELO_AST_CANCEL) {
        *(bool *)ctx = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref stmt_holds_cancel (codegen_gate_internal.h). */
bool
stmt_holds_cancel(const velo_ast_node_t *st)
{
    bool found = false;
    (void)velo_ast_visit(st, cancel_visit, &found);
    return found;
}

/* @ref stmt_needs_walker (codegen_gate_internal.h). */
bool
stmt_needs_walker(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    return node_has_async_or_call(cg, mod, st) ||
           stmt_has_nested_loop_escape(st) || stmt_has_joining_escape(cg, st) ||
           stmt_holds_cancel(st);
}

/* @ref cg_match_walks (codegen_gate_internal.h). */
bool
cg_match_walks(const cg_t *cg, uint16_t mod, const velo_ast_node_t *m)
{
    return stmt_needs_walker(cg, mod, m) || block_has_own_loop_ctrl(m);
}

/* A `return` the Domain-body walker sees as its own statement. The emitter's
 * RETURN arm hoists a whole parking call or a `!` over one; any other value it
 * reads through the sync expression lowerer, so the value faces the same
 * walked_plain_stmt_ok every other walked statement does, after the named
 * await refusal: an await still here is one the park hoist could not bind
 * (codegen_park_hoist.c), and the walker has no lowering for it. */
static bool
domain_return_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (expr_holds_await(st->a)) {
        return CG_DECLINE(st, "an await in a return value does not lower "
                              "(bind it first: `r = await h` then `return r`)");
    }
    /* node_has_async counts a close, which never parks and lowers as a value:
     * it is not a park this arm has to refuse. */
    bool ok = node_is_chan_close(st->a) ? native_stmt_ok(cg, mod, st)
                                        : walked_plain_stmt_ok(cg, mod, st);
    if (!ok) {
        return CG_DECLINE(st, "a `return` value in a Domain body does not "
                              "lower: this value has no hoist (bind it first)");
    }
    return true;
}

bool
domain_branch_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *block)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return CG_DECLINE(block, "not a block");
    }
    for (size_t i = 0; i < block->items.count; i++) {
        const velo_ast_node_t *st = block->items.items[i];
        /* classify FIRST, then decide admissibility per shape.
         * The switch below has NO `default:` (see cg_stmt_shape_t's own doc,
         * codegen_gate_internal.h) -- every shape classify_async_stmt can
         * produce gets its own case, even the ones this Domain body has never
         * needed to treat specially (CG_STMT_BREAK_CONTINUE below shares
         * CG_STMT_PLAIN's fallback verbatim, rather than being silently
         * swallowed by an omitted case). */
        switch (classify_async_stmt(cg, mod, st)) {
        case CG_STMT_PASS:
            continue;
        case CG_STMT_SLEEP:
            /* A sleep parks the owner mid-Domain-body (before the drain-join),
             * lowered by the same emit_async_branch walk as everywhere else;
             * the duration must be a native int. (await/spawn already park here
             * — a bare sleep is the same kind of park, just timer-driven.) */
            if (!native_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_CANCEL:
            /* `d.cancel()` — one runtime call, no park, no state.
             *
             * The Domain NAME needs no validation here: the CHECKER owns the
             * rule (tc_t's domain stack — velo_lang_codegen_c runs
             * the checker, so a wrong name never reaches this arm). */
            continue;
        case CG_STMT_RETURN:
            /* A `return` the Domain-body WALKER will see as its own statement.
             * It lowers: emit_async_branch emits the block's drain-join ahead
             * of it, so the escape joins instead of orphaning the children.
             *
             * At any statement level the WALKER visits — this gate is
             * recursive and also serves a park-bearing `if`'s branches and a
             * match arm, so a return there lowers too. What stays declined is
             * a return the walker never gets between: one buried inside a
             * park-free `for` no resumable arm takes is emitted wholesale
             * by the sync lowerer, and
             * domain_branch_plain_stmt_ok's stmt_has_joining_escape declines
             * it (select arms inherit it: they route through
             * domain_branch_ok whole); a buried `fail` / `!` likewise. A
             * park-free `if` / `match` holding one is walked (the IF / MATCH
             * arms below route on the same predicate), and so is a loop that
             * lowers resumably (CG_STMT_LOOP_PARK, loop_lowers_resumable),
             * so `if c: return 99` and `for v in xs: y = f(v)!` lower. A
             * `!` nested in the value (`return f(x)! * 2`) takes the
             * walker's edge (emit_async_nested_tryprop_open). */
            if (!domain_return_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_WITH_DOMAIN:
            /* A NESTED `with Domain()` — admitted: the
             * emitted task struct carries ONE NURSERY SLOT PER LEXICAL NESTING
             * LEVEL (task_nursery_slots), the emitter addresses its own depth,
             * and an escape leaving K scopes emits K drain-joins.
             *
             * Recursing through native_domain_ok, NOT straight to
             * domain_branch_ok, so an inner block faces every rule an outer one
             * does — the bounded-deadline decline above all, since this
             * backend parks its join unbounded and a nested `Domain(50ms)`
             * would otherwise lower as an unbounded block that silently never
             * times out. Reaching for domain_branch_ok here would have skipped
             * that check and turned a DECLINE into a divergence. */
            if (!native_domain_ok(cg, mod, st)) {
                return CG_DECLINE(st, "a nested Domain does not lower");
            }
            continue;
        case CG_STMT_BLOCK:
            /* A desugared BLOCK spliced in as an ordinary Domain-body
             * statement — the with-file desugar (parse_with_file's `{
             * name = resource; defer: close(name); <body...> }`), one
             * block-defer scope with no async construct of its own, and
             * IDENTICALLY the destructuring-unpack desugar
             * (desugar_unpack's `{ tmp = rhs; a = tmp[0]; b = tmp[1]; ...
             * }`, parser.c — its own doc names "the with-file discipline"
             * for exactly this reason: same LET-as-first-item, same
             * splice-not-nest shape), whose `tmp = rhs` is the identical
             * LET-TRYPROP-root escape when `rhs` is itself fallible
             * (`a, b = pair() !`). Recurse with the SAME grammar this
             * function already enforces for every other Domain-valid
             * block (a nested
             * `with Domain()`'s body one arm up, an if/match branch, a loop
             * body): a BLOCK is just another sequence of Domain-valid
             * statements, so a `!` buried on the LET's rhs (`f = open(p)!`)
             * gets the LET-TRYPROP-root arm below exactly as it would if
             * written at this level directly, instead of being read as an
             * opaque escape with no walker arm.
             *
             * Without this arm the BLOCK would fall to the generic
             * native_stmt_ok pass at the bottom of this loop, whose
             * escape fall-through (stmt_has_joining_escape) declines it as
             * "an escape buried inside this statement has no walker arm in a
             * Domain body": the escape is reachable, just one level too deep
             * for this loop to see without descending into the BLOCK itself.
             * emit_async_branch's matching BLOCK arm recurses the same
             * way, so the two stay the equivalence this file's header
             * comment requires. */
            if (!domain_branch_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_FAIL:
            /* A statement-level `fail E(...)` — it ESCAPES the block and now
             * CLOSES it on the way out, through emit_async_branch's FAIL arm:
             * this scope's error-exit defers, its drain-join, then the outer
             * scopes', innermost first. The same shape as the `return` arm
             * beside it, and the same reason it is admitted — the WALKER sees
             * the statement, so it can emit the join around it.
             *
             * The error construction still has to lower on its own
             * (native_stmt_ok's FAIL case is native_expr_ok of the error
             * expression), so a `fail` over a non-native construction declines
             * here rather than in the emitter. */
            if (!native_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_TRYPROP_ROOT: {
            /* a TRYPROP-wrapped sync-call-to-async root
             * (`r: T = f() !`) NESTED in a loop/if body INSIDE a `with
             * Domain()` reaches this arm too (domain_branch_ok recurses
             * into itself for CG_STMT_LOOP_PARK / CG_STMT_IF / CG_STMT_MATCH
             * bodies) — and before this check it fell straight into the
             * bare_prop/native_stmt_ok dispatch below, which ADMITS it for
             * the identical reason async_branch_ok's sibling arm did
             * (native_tryprop_root_ok itself calls call_to_async_ok). The
             * walker's hoist/rewrap/escape-join composition then evaluated
             * the wrapped call as a plain expression with no spawn at all,
             * emitting C that does not compile ("implicit declaration of
             * function") — worse than an un-named decline. Checked here,
             * through the SAME shared predicate the sibling arm uses, so
             * the two gates cannot drift on which TRYPROP roots this
             * walker can actually lower. This arm also runs for the
             * Domain's own IMMEDIATE-level statements (native_block_ok's
             * generic per-statement check calls native_domain_ok, which
             * calls this function, ahead of the task-top WITH-body walk's
             * own async-call scan below it) — so an async-callee root
             * right at the Domain's top level now declines HERE, by this
             * name, rather than reaching that later walk's "an async call
             * nested inside a Domain-body branch" message at all. */
            /* the parking-operand `!` — see async_branch_ok's
             * twin arm. Its error edge leaves the Domain through the same
             * hoist/rewrap/escape-join composition as any other `!` here. */
            if (stmt_tryprop_park_prop(cg, mod, st) != NULL) {
                if (!native_stmt_ok(cg, mod, st)) {
                    return false;
                }
                continue;
            }
            if (stmt_is_async_call_root(cg, mod, st)) {
                return CG_DECLINE(
                    st, "a TRYPROP-wrapped sync-call-to-async root over a "
                        "runtime=\"complex\" @extern does not lower inside a "
                        "loop body or an async branch -- only the task's own "
                        "top level admits it");
            }
            /* `!` LEAVING the Domain on error — admitted since the TRYPROP
             * preamble split: the walker's TRYPROP arm now
             * composes hoist -> re-wrapped store -> interleaved defers/joins
             * -> jump, exactly as the FAIL arm does, with the joins inside
             * the CONDITIONAL error arm (the ok path falls through to the
             * block's end-join). The admission is the sync gate's own
             * TRYPROP-root rules — a bare root, or a LET / plain-`=` IDENT
             * binding whose rhs is the TRYPROP — which native_stmt_ok
             * already carries for the LET/ASSIGN forms; the bare form is
             * native_tryprop_root_ok directly (native_stmt_ok has no bare-
             * TRYPROP statement arm). What stays declined is the BURIED `!`
             * (inside a sync-lowered `for`) via the stmt_has_joining_escape
             * fall-throughs (a park-free if / match / resumable loop holding
             * one is walked)
             * — the same rule as buried fail/return, and
             * the escape-join count trusts those guards identically. The
             * async-callee case just above is excluded first, so this
             * admission (and native_tryprop_root_ok's own call_to_async_ok
             * check inside it) only ever fires for an ordinary,
             * non-async-callee `!` root.
             *
             * the BARE form's real spelling from the parser is
             * `st->kind == VELO_AST_EXPR_STMT` wrapping the TRYPROP in
             * `->a` — every bare expression statement is wrapped that way
             * (parser.c never special-cases TRYPROP), so the first disjunct
             * classify_async_stmt tries (`st->kind == VELO_AST_TRYPROP`
             * directly) is reachable only from a macro-synthesized tree
             * that skips the wrapper; both spellings are admitted
             * identically here. */
            const velo_ast_node_t *bare_prop =
                st->kind == VELO_AST_TRYPROP
                    ? st
                    : (st->kind == VELO_AST_EXPR_STMT ? st->a : NULL);
            if (bare_prop != NULL) {
                if (!native_tryprop_discard_ok(cg, mod, bare_prop)) {
                    return CG_DECLINE(st, "`!` root does not lower natively");
                }
            } else if (!native_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        }
        case CG_STMT_SELECT:
            if (!native_select_ok(cg, mod, st, /*in_domain=*/true)) {
                return false;
            }
            continue;
        case CG_STMT_IF:
            /* classify_async_stmt's CG_STMT_IF fires for EVERY `if`, park-
             * free or not (it must, to match async_branch_ok's own
             * unconditional IF test) — so THIS gate still applies its own
             * park-or-call gate before reaching for native_domain_if_ok,
             * exactly as it always has; a park-free if falls to the same
             * plain-statement admission as CG_STMT_PLAIN below. A
             * park-free if holding a labelled jump out of a nested loop
             * (stmt_has_nested_loop_escape) is walked by
             * emit_async_if too, so it faces the same recursive gate — as
             * does one holding a `return` / `fail` / `!` the exit plan says
             * leaves the Domain (stmt_has_joining_escape, * the walker's arms
             * emit its join). */
            if (stmt_needs_walker(cg, mod, st)) {
                if (!native_domain_if_ok(cg, mod, st)) {
                    return false;
                }
                continue;
            }
            if (!domain_branch_plain_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_AWAIT_EXPR:
            /* An expression-position await — `r = r + await h`, or
             * `match await h:` (whose shape must be tried BEFORE the park-
             * bearing MATCH shape below, which would otherwise claim it and
             * refuse its scrutinee — classify_async_stmt's own ordering
             * keeps that). Vetted by its own gate; the walker's arm
             * ordering mirrors this one. */
            if (!domain_await_expr_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_MATCH:
            /* classify_async_stmt's CG_STMT_MATCH fires for EVERY `match`,
             * park-free or not (see its own doc) -- so, exactly like
             * CG_STMT_IF above, this gate re-applies its own park-or-call
             * test before reaching for native_async_match_ok; a park-free
             * match falls to the same plain-statement admission as
             * CG_STMT_PLAIN — unless a labelled jump leaves it through a
             * nested loop, or it holds an escape the exit
             * plan says leaves the Domain (as the `if` arm
             * above), which emit_async_match walks. */
            if (cg_match_walks(cg, mod, st)) {
                /* A park-bearing `match` in the Domain body — the twin of
                 * the `if` arm above, and the same machinery:
                 * native_async_match_ok vets the subject and patterns
                 * exactly as at the top level, with the arms gated
                 * DOMAIN-valid so a spawn / await / recv inside one lowers
                 * against the nursery. emit_async_branch already routes a
                 * park-bearing MATCH to emit_async_match, whose arm walk is
                 * emit_async_branch itself, so the emitter needed nothing —
                 * the same way coop-in-Domain landed. */
                if (!native_async_match_ok(cg, mod, st, /*in_domain=*/true)) {
                    return false;
                }
                continue;
            }
            if (!domain_branch_plain_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_LOOP_COOP:
            /* A coop loop in the Domain body: the same self-looping
             * budget-yield lowering as everywhere else (emit_async_branch's
             * coop arm), its body gated DOMAIN-valid so a spawn/await inside
             * lowers against the nursery. */
            if (!(st->kind == VELO_AST_WHILE
                      ? native_coop_while_ok(cg, mod, st, /*in_domain=*/true)
                      : native_coop_for_ok(cg, mod, st, /*in_domain=*/true))) {
                return false;
            }
            continue;
        case CG_STMT_LOOP_RECV:
            /* A recv-LOOP in the Domain body: an owner draining a channel its
             * children feed, rather than receiving once (the standalone
             * recv) or delegating to a consumer task.
             *
             * ORDER IS THE CONTRACT HERE: classify_async_stmt tries
             * CG_STMT_LOOP_COOP before CG_STMT_LOOP_RECV before
             * CG_STMT_LOOP_PARK, because emit_async_branch dispatches in
             * exactly that order (coop flag, then recv-first WHILE, then
             * plain park-loop) — a classifier that reached this shape
             * through the plain-loop test instead would be gate/emitter
             * drift. native_park_loop_ok's
             * explicit recv-first exclusion is the other half of the same
             * agreement.
             *
             * The loop's own body tail is gated by while_is_recv_loop and
             * never delegates here — so a Domain body's richer statement set
             * (spawn, await, a nested match) cannot leak into the tail.
             * The tail is not purely sync: a
             * BOUNDED send parks there (routed through emit_async_send_park
             * — the one exception to the sync lower_native_stmt tail);
             * everything else stays park-, return- and loop-control-free. */
            if (!while_is_recv_loop(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_LOOP_PARK:
            /* A plain for/while that spawns+awaits each iteration —
             * emit_async_loop's plain path. A recv-FIRST `while` the
             * recv-loop emitter lowers never reaches this shape
             * (classify_async_stmt already claimed it as CG_STMT_LOOP_RECV
             * above); one whose tail parks does, and is an
             * ordinary park loop. Both answers come from the one predicate,
             * while_lowers_as_recv_loop, which native_park_loop_ok's own
             * exclusion asks too. */
            if (!native_park_loop_ok(cg, mod, st, /*in_domain=*/true)) {
                /* native_park_loop_ok names its own refusals (a buried
                 * break/continue, a `while` condition, a channel `for`); an
                 * unsupported `for` iterable still returns unnamed from
                 * deeper in it (the disjunction trap --why-not-native's
                 * design note names), so this arm names the family the same
                 * way its async-branch twin does. */
                return CG_DECLINE(
                    st, "this park loop does not lower in a Domain body -- a "
                        "break/continue the emitter cannot thread, or an "
                        "unsupported loop header");
            }
            continue;
        case CG_STMT_SOCKET_PARK_BIND:
            /* `c = accept(s)` / `msg = sock_recv(c)` / `chunk = sock_read(c,
             * n)` directly in the Domain body — an fd park, lowered by the SAME
             * emit_async_branch walk (its socket-park arm,
             * codegen_async_branch.c) that already lowers this shape everywhere
             * else a Domain-valid block can appear. Mirrors async_branch_ok's
             * twin arm exactly (stmt_is_socket_park_bind's own doc names both
             * readers): missing here, a bare `c: Socket = accept(s)` as a
             * Domain-body statement fell through to the generic native_stmt_ok
             * pass (which admits it — an ordinary LET) and then declined on
             * `node_has_async_or_call` for want of a walker arm the emitter
             * already has (the literal accept-loop-inside-one-Domain shape).
             * native_stmt_ok vets the socket-arg shape, exactly as the async
             * twin does. */
            if (!native_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_COMPOUND_AWAIT:
            /* `target += await X` — not an async_stmt_binding (a compound
             * assign reads its target), so vetted through its own gate. */
            if (!domain_compound_await_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_SPAWN_BIND: {
            const char *nm;
            uint32_t nl;
            const velo_ast_node_t *rhs = NULL;
            /* async_stmt_binding cannot fail here: classify_async_stmt only
             * returns this shape after this exact decode already matched --
             * and NOTE @p rhs is not always @p st->b: async_stmt_binding
             * also matches a bare unbound `spawn X()` EXPR_STMT, whose rhs
             * is st->a. */
            (void)async_stmt_binding(st, &nm, &nl, &rhs);
            if (!native_spawn_ok(cg, mod, rhs)) {
                return false;
            }
            continue;
        }
        case CG_STMT_AWAIT_BIND: {
            const char *nm;
            uint32_t nl;
            const velo_ast_node_t *rhs = NULL;
            /* Same decode caveat as CG_STMT_SPAWN_BIND above; domain_await_ok
             * itself declines a NULL @p nm (a bare, unbound `await h`). */
            (void)async_stmt_binding(st, &nm, &nl, &rhs);
            if (!domain_await_ok(cg, mod, st, nm, rhs)) {
                return false;
            }
            continue;
        }
        case CG_STMT_ASYNC_CALL_BIND:
            /* A sync-call-to-async ROOT nested in a Domain-body branch or
             * loop (CPLX-LOOP-ROOT) — `v = slow(7)` rides the Domain's own
             * nursery, exactly as at the WITH body's immediate level;
             * emit_async_branch's binding-chain call arm lowers both.
             * call_to_async_ok is the one admission authority; an
             * inadmissible call refuses with its named declines rather than
             * falling to the buried-park belt. classify_async_stmt restricts
             * this shape to LET/ASSIGN (never a bare EXPR_STMT), so @p st->b
             * IS the decoded rhs here, unlike the two binds just above. */
            if (!async_call_bind_type_ok(cg, mod, st) ||
                !call_to_async_ok(cg, mod, st->b)) {
                return false;
            }
            continue;
        case CG_STMT_RECV_BIND:
            /* A STANDALONE recv — the owner receiving from the children it
             * spawned, or any single recv. Parks exactly like an await;
             * emit_async_recv_park lowers it with no surrounding loop. */
            if (!recv_bind_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_RECV_DISCARD:
            /* A bare, DISCARDED `recv(ch)` in the Domain body
             * — the standalone-bind arm's own twin, admitted by
             * recv_discard_ok (the same recv_call_ok shape rule, with no
             * destination to layer a compound-op restriction on top of).
             * emit_async_branch's mirroring arm lowers it through the same
             * park machinery a bound recv uses, releasing a by-reference
             * element's region at once instead of persisting it for a name
             * that will never read it. */
            if (!recv_discard_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_COMPLEX_NONE_CALL:
            /* GIR1: the bare None-complex park inside a Domain body — the
             * fixture's own `_loop_run(loop)` position. Vetted by the same
             * EXPR_STMT gate arm (native_stmt_ok routes there). */
            if (!native_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        case CG_STMT_HOISTED_CALL_DISCARD:
            /* the CPLX-LOOP-ROOT twin of the LET/ASSIGN binding
             * arm above, for a bare DISCARDED call — `slow(4)` rides the
             * Domain's own nursery exactly as `v = slow(7)` does;
             * emit_async_branch's EXPR_STMT arm lowers both through the
             * same statement dispatch. classify_async_stmt already ran
             * hoisted_async_call_ok to produce this shape, so admission
             * needs nothing further here. */
            continue;
        /* CG_STMT_CHAN_SEND and CG_STMT_CHAN_CLOSE share this body -- both
         * admit through native_stmt_ok ALONE, for different shapes but the
         * identical vetting call, so clang-tidy's bugprone-branch-clone
         * reads two textually-identical branches unless they are merged. */
        case CG_STMT_IO_PARK:
        case CG_STMT_SERVED_PARK:
        case CG_STMT_CHAN_SEND:
            /* A NESTED send in the Domain body — the owner feeding its own
             * children. native_stmt_ok vets the send itself (the element's
             * boundary-copyability for a by-ref one, and the re-readable
             * channel operand under the chan-cap latch, chan_park_operand_ok);
             * emit_async_branch's send arm lowers it, parking on a full channel
             * when bounded. */
        case CG_STMT_CHAN_REPLY:
            /* A `reply(ch, v)` answers like a close is
             * dropped: never a park, vetted by native_stmt_ok's reply arm
             * (chan_reply_ok), lowered by the sync statement emitter. */
        case CG_STMT_CHAN_CLOSE:
            /* A bare `close(ch)` in the Domain body — the owner
             * dropping its own endpoint, e.g. after every child that sends on
             * it has been awaited. native_stmt_ok vets the close itself (the
             * channel operand); emit_async_branch's mirroring arm lowers it
             * with the ordinary sync statement emitter, since a close needs
             * no park machinery wherever it appears. */
            if (!native_stmt_ok(cg, mod, st)) {
                return false;
            }
            /* Each lowers through lower_native_stmt, whose sync hoist cannot
             * host the join a `!` leaving the Domain owes (`print(f()!)`
             * under the pipe latch is an IO park). */
            if (stmt_has_joining_escape(cg, st)) {
                return CG_DECLINE(st, "the exit plan has an escape in this "
                                      "I/O park, send, reply or close that "
                                      "leaves the Domain: its join is a park "
                                      "the statement's sync lowering cannot "
                                      "host");
            }
            continue;
        case CG_STMT_BREAK_CONTINUE:
            /* A bare break/continue directly in a Domain body has no
             * special Domain-side handling (its own loop, if any, is
             * threaded by the LOOP gate that recursed into this body, not
             * by this function) — falls to the same plain-statement
             * admission as CG_STMT_PLAIN. */
        case CG_STMT_PLAIN:
            /* An ordinary native statement (incl. a park-free if / loop, and
             * a bare break/continue). See domain_branch_plain_stmt_ok's own
             * doc for the THREE-CAUSE decline it reports. */
            if (!domain_branch_plain_stmt_ok(cg, mod, st)) {
                return false;
            }
            continue;
        }
    }
    return true;
}

bool
native_domain_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *with)
{
    if (with->b == NULL || with->b->kind != VELO_AST_BLOCK ||
        with->b->items.count == 0) {
        return CG_DECLINE(with, "no Domain body block");
    }
    /* The nesting CAP. Checked from this node down, so it holds at every level
     * rather than only at the outermost, and it is a DECLINE — the program is
     * legal and the VM lowers it (its own cap is 64, higher because a called
     * helper's Domain adds DYNAMIC depth there). Here the emitter's scope stack
     * and the struct's nursery array are both this size, so admitting past it
     * would be a buffer overrun rather than a wrong answer. */
    if (subtree_domain_depth(with) > VELO_CG_MAX_DOMAIN_DEPTH) {
        return CG_DECLINE(with, "Domain nesting deeper than "
                                "VELO_CG_MAX_DOMAIN_DEPTH");
    }
    /* A `spawn … inside <d>` / `cancel <d>` naming any Domain but the
     * innermost open one never reaches here: the CHECKER rejects it (tc_t's
     * domain stack, typecheck_stmt.c), and velo_lang_codegen_c always runs
     * the checker. The gate's old restatement of that rule
     * (domain_names_bind_innermost) declined nothing and is gone. */
    const velo_ast_node_t *deadline = velo_ast_with_deadline(with);
    if (deadline != NULL && ctype_of(deadline) != CT_INT) {
        /* The deadline must be an int (milliseconds). Checker twin:
         * typecheck_stmt.c:3109 ("Domain requires a duration"). */
        return CG_CHECKER_BELT(with, "`with Domain(<deadline>)`: the deadline "
                                     "is not an int (checker: Domain "
                                     "deadline type)");
    }
    /* The operand is an ordinary expression, evaluated once: it goes through
     * native_expr_ok like every other operand (a call to a parking task, an
     * unlowerable call). Without this the gate admitted `Domain(w(50))` with
     * a parking `w` and the emitter wrote a call to the nonexistent
     * velo_user_w (F4). Same shape as the select timeout. */
    if (deadline != NULL && !native_expr_ok(cg, mod, deadline)) {
        return CG_DECLINE(with, "`with Domain(<deadline>)`: the deadline "
                                "expression does not lower natively");
    }
    /* `session=`: the checker's int `_id` read, evaluated once like the
     * deadline. */
    const velo_ast_node_t *session = velo_ast_with_session(with);
    if (session != NULL && (ctype_of(session->a) != CT_INT || !session->flag)) {
        return CG_CHECKER_BELT(with, "`with Domain(session=)`: the value is "
                                     "not the checker's int read (checker: "
                                     "tc_check_domain_session)");
    }
    if (session != NULL && !native_expr_ok(cg, mod, session->a)) {
        return CG_DECLINE(with, "`with Domain(session=)`: the session "
                                "expression does not lower natively");
    }
    if (!domain_branch_ok(cg, mod, with->b)) {
        return CG_DECLINE(with,
                          "a statement in the Domain body does not lower");
    }
    return true;
}
