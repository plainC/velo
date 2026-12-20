/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_expr_literal.c
 * @brief Lambdas, literals, the conditional join and expected-type checking.
 *
 * Lambdas, list/tuple/dict literals, the conditional-expression join,
 * expected-type (bidirectional) checking and int->float widening marks. Called
 * from check_expr_impl (typecheck_expr.c). See typecheck.c's own top-of-file
 * doc for the two-pass checker this file is a satellite of.
 */

#include <stdbool.h>

#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"

static type_t check_lambda_impl(tc_t *tc, const velo_ast_node_t *node,
                                const tc_sig_t *expected);

/* The in_lambda window: `!` is banned inside (see the tc_t field) — a
 * wrapper so the flag restores on every return path of the impl. */
type_t
check_lambda(tc_t *tc, const velo_ast_node_t *node, const tc_sig_t *expected)
{
    bool saved = tc->in_lambda;
    int saved_floor = tc->lambda_nsyms;
    const velo_ast_node_t *saved_lambda = tc->cur_lambda;
    tc->in_lambda = true;
    tc->cur_lambda = node; /* its parameters' slots (DEC-802-4 (b)) */
    /* Everything defined so far is OUTSIDE this lambda: a read of it from
     * the body is a capture (lambda_capture_crosses_ok). The parameters are
     * defined above this mark by check_lambda_impl. */
    tc->lambda_nsyms = tc->nsyms;
    /* A lambda body is compiled in a fresh compiler with NO open Domain
     * (compiler.c `lco`), and may be called after the block has closed: a
     * `spawn ... inside d` there names no Domain. Zero the stack here so the
     * checker refuses it with the VM's message. */
    int saved_domains = tc->n_domains;
    tc->n_domains = 0;
    type_t t = check_lambda_impl(tc, node, expected);
    tc->n_domains = saved_domains;
    tc->in_lambda = saved;
    tc->lambda_nsyms = saved_floor;
    tc->cur_lambda = saved_lambda;
    return t;
}

/* (docs/function-values-design.md §3.4, the rule beside the
 * crossing table's FUNC row): a function value crosses a task boundary by
 * COPYING its captures -- the record is a struct of them -- and a Socket /
 * File / Chan / Future / TlsConn (or a value holding one) has no copy: a
 * handle MOVES on a proof the checker makes for a plain spawn ARGUMENT
 * (mark_moved_spawn_args), a conduit is REFUSED on a result edge, and neither
 * answer is expressible for one slot inside a record. So a lambda may not
 * capture such a value AT ALL -- refused here, at the capture (the IDENT in
 * the body that resolves below the lambda's symbol floor), not at a crossing
 * site, where the static type `(int) -> int` names no capture. Conservative
 * by construction: a lambda that never crosses is refused too -- the design's
 * DEC-567-10 (PROPOSED by S4; the per-signature alternative and the
 * flow-sensitive widening are its options). The sym's type is walked with
 * tls_reach's first pass; a generic implementor behind a protocol leaves the
 * question open, settled after the fixpoint over its recorded instances
 * (tc_defer_reach). */
bool
lambda_capture_crosses_ok(tc_t *tc, const sym_t *s, const velo_ast_node_t *at)
{
    if (!tc->in_lambda || (int)(s - tc->syms) >= tc->lambda_nsyms) {
        return true; /* not a capture: the lambda's own binding */
    }
    if (s->flow.ty.kind == TY_OPTIONAL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a lambda cannot capture '%.*s' (%s) yet: bind its tested "
                "value to a plain local first",
                (int)at->text_len, at->text, tn(s->flow.ty));
        return false;
    }
    /* a protocol/sum-typed local bound by its declaration to a
     * concrete struct (`s: Sized = Box(1, 2)`) holds exactly that type, so
     * walk it, not every implementor of the declared type. */
    type_t held = tc_conc_usable(tc, s) ? s->flow.conc : s->flow.ty;
    bool open = false;
    if (tc_type_reaches_task_bound(tc, held, &open)) {
        char any[256];
        if (tc_reach_gave_up(tc, any, sizeof any)) {
            tc_reach_fail(tc, TC_REACH_LAMBDA_CAPTURE, s->flow.ty, at);
            return false;
        }
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, at,
            "a lambda cannot capture '%.*s' (%s): a function value crosses "
            "a task boundary by copying its captures, and a Socket, File, "
            "Chan, Future, TlsConn or shared collection (or a value holding "
            "one) cannot be copied -- bind what the lambda needs from it "
            "before the "
            "lambda, or pass it to the task as a parameter",
            (int)at->text_len, at->text, tn(s->flow.ty));
        return false;
    }
    if (open) {
        tc_defer_reach(tc, TC_REACH_LAMBDA_CAPTURE, held, s->flow.ty, at);
    }
    return true;
}

/* Too many lambda params to record in a tc_sig_t -- reject, but still
 * bind the params + walk the body (split out of
 * check_lambda_impl, which was still over budget). Always returns. */
static type_t
check_lambda_too_many_params(tc_t *tc, const velo_ast_node_t *node, int np,
                             bool *handled)
{
    *handled = false;
    if (np > TC_MAX_PARAMS) {
        /* More params than a signature can record, so their types can never be
         * recovered — the lambda cannot be typed statically. Reject it rather
         * than degrade to an opaque Func with `any` params (implicit-any
         * residue). Still bind the params + walk the body so a nested construct
         * is checked and no param reads as an unbound name. */
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a lambda takes at most %d parameters", TC_MAX_PARAMS);
        }
        int saved = tc->nsyms;
        for (int i = 0; i < np; i++) {
            const velo_ast_node_t *p = node->items.items[i];
            sym_define_shadow(tc, p->text, p->text_len, scalar(TY_ANY), true,
                              false);
        }
        (void)check_expr(tc, node->a);
        tc->nsyms = saved;
        *handled = true;
        return scalar(TY_FUNC);
    }
    return scalar(TY_ANY);
}

/* May a lambda whose body has type @p body ADOPT the expected return @p
 * ret? @p body_node is the body expression. Only for the
 * conversions a `return` performs on both
 * backends with nothing but the target type: int -> float (the VM's I2F on
 * widen_float, C's own conversion natively), a struct or the None LITERAL
 * into a sum / protocol (the VM's value is already the slot's; native wraps
 * it into a velo_cgproto, lower_native_expr_to), and the None literal into
 * a struct (a NULL reference on both). Anything else assignable but not the
 * same type (an ok value into an error union, a refinement, an `any` position
 * of an unbound generic) keeps the body's own type, and the caller reports the
 * mismatch as before. */
static bool
lambda_ret_adopts(const velo_ast_node_t *body_node, type_t body, type_t ret)
{
    if (type_same(&body, &ret) || type_has_any(&ret) ||
        !assignable(body, ret) || ret.refine != NULL) {
        return false;
    }
    /* None adopts only as the LITERAL (review should-fix): a None-typed
     * CALL is a void expression, which native cannot return as a value. */
    bool none_literal = body.kind == TY_NONE && body_node != NULL &&
                        body_node->kind == VELO_AST_NONE;
    switch (ret.kind) {
    case TY_FLOAT:
        return body.kind == TY_INT;
    case TY_SUM:
    case TY_PROTOCOL:
        return body.kind == TY_STRUCT || none_literal;
    case TY_STRUCT:
        return none_literal;
    default:
        return false;
    }
}

static type_t
check_lambda_impl(tc_t *tc, const velo_ast_node_t *node,
                  const tc_sig_t *expected)
{
    int np = (int)node->items.count;
    tc_fx_shape_of((velo_ast_node_t *)node); /* the effect seed's key */
    check_unique_names(tc, node,
                       (const velo_ast_node_t *const *)node->items.items,
                       node->items.count, "lambda parameter");
    if (tc->failed) {
        return scalar(TY_FUNC);
    }
    {
        bool arm_handled = false;
        type_t arm_r = check_lambda_too_many_params(tc, node, np, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* Bind each param to the expected type (bidirectional inference) when the
     * expected function type's arity matches. Lambda params carry no annotation
     * (the grammar takes bare names), so an expected function type flowing in
     * from context — a typed initialiser (`square: (int) -> int = lambda y:
     * …`), a typed argument/container element, or a declared `return` type — is
     * the ONLY source of a param's type. With no expectation the type cannot be
     * inferred (the checker is single-pass, so the body can't drive it): reject
     * it rather than silently assuming int, which would let the lambda be
     * applied to a mismatched type. A zero-param lambda has nothing to infer,
     * so it is always fine. */
    bool use_expected = expected != NULL && expected->nparams == np;
    if (!use_expected && np > 0 && !tc->failed) {
        const velo_ast_node_t *p0 = node->items.items[0];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "cannot infer the type of lambda parameter '%.*s'; give the "
                "lambda an expected type (e.g. `f: (int) -> int = lambda %.*s: "
                "…`)",
                (int)p0->text_len, p0->text, (int)p0->text_len, p0->text);
    }
    /* inferred comes from tc's sig-scratch pool: tc_sig_t is
     * over 2.5 KiB, and lambdas nest (an argument can itself be a lambda),
     * so this is on the recursive expression-checking path. Popped before
     * the return below. */
    tc_sig_t *inferred = tc_sig_push(tc);
    if (inferred == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_FUNC);
    }
    *inferred = (tc_sig_t){0};
    inferred->nparams = np;
    int saved = tc->nsyms;
    for (int i = 0; i < np && use_expected && !tc->failed; i++) {
        /* An expected parameter type holding `any` at any depth is no type
         * source: it can only be a generic's type variable no argument bound
         * (substituted to `any` -- through a struct
         * constructor, a container literal, a `List[T]` position), and a
         * parameter typed by it would carry `any` into the lambda's
         * signature and both backends. Refused here, once, for every shape;
         * check_task_sig_call's deferral names the generic for a direct
         * argument first. */
        if (type_has_any(&expected->params[i])) {
            const velo_ast_node_t *p = node->items.items[i];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "cannot infer the type of lambda parameter '%.*s': its "
                    "expected type %s still holds a generic's unbound type "
                    "parameter; pass a typed function value instead",
                    (int)p->text_len, p->text, tn(expected->params[i]));
        }
    }
    for (int i = 0; i < np; i++) {
        const velo_ast_node_t *param = node->items.items[i];
        type_t pt = use_expected ? expected->params[i] : scalar(TY_ANY);
        inferred->params[i] = pt;
        /* (DEC-802-8 (a)): a parameter whose expected position
         * is `(mut T)` is itself `mut` -- the lambda's signature keeps the
         * bit, so it fits the slot it was typed by -- and like a task's
         * parameter it is the CALLER's object (borrowed); an immutable one
         * is frozen. */
        bool pmut = use_expected && ((expected->mut_params >> i) & 1u);
        if (pmut) {
            inferred->mut_params |= 1u << i;
        }
        sym_define_shadow(tc, param->text, param->text_len, pt, true, pmut);
        tc_bind_param_frozen(tc, param, pt, pmut);
    }
    /* The body -> the return type. With an expectation, its RETURN flows
     * into the body exactly as a declared type flows into an initialiser:
     * a body that is itself a lambda infers its
     * params from it (`outer: (int) -> (int) -> int = lambda x: (lambda y:
     * x + y)`, a `-> (int) -> (int) -> int` task's `return lambda x: lambda
     * y: ...`), and a container literal body is typed by it the way an
     * annotated `xs: List[T] = [...]` is. The return is still the body's
     * own type -- no conversion is inserted (that is a separate decision) -- so
     * a body that does not already have the expected return stays the mismatch
     * the caller reports. */
    inferred->ret = use_expected
                        ? check_expr_expected(tc, node->a, expected->ret)
                        : check_expr(tc, node->a);
    if (use_expected && !tc->failed && !tc->shared_generic_default &&
        lambda_ret_adopts(node->a, inferred->ret, expected->ret)) {
        /* CONTEXTUAL RETURN TYPING: the lambda ADOPTS the
         * expected return, and its body converts at the lambda's OWN
         * return -- the one conversion site, inside the lambda, exactly
         * where a task declared `-> float` / `-> Shape` converts its
         * `return`. The VM widens on the body's widen_float mark (its I2F
         * lands in the lambda's chunk); a struct / None needs nothing on
         * the VM, and native's helper lowers the body through
         * lower_native_expr_to the lambda's return ctype. A call through
         * the value then reaches a function of exactly the slot's type, so
         * function types stay INVARIANT: only a lambda, whose body
         * the checker sees, adopts -- a named function value does not. */
        mark_widen(node->a, inferred->ret, expected->ret);
        inferred->ret = expected->ret;
    }
    tc_note_captures(tc, node->a, saved); /* DEC-802-9: closure aliases */
    tc_lambda_borrow(tc, node, saved);    /* DEC-802-4 (b) */
    tc->nsyms = saved;                    /* pop the lambda's params */
    /* Its EFFECT SET is the stamp tc_fx_settle made exact from the recorded
     * body; the real check reads the settled one (the settling copies,
     * typecheck_effects.c). */
    ((velo_ast_node_t *)node)->fx_stamp |= tc_fx_seed_of(tc, node);
    inferred->effects = node->fx_stamp;
    const struct sig_s *interned = intern_sig(tc, inferred);
    tc_sig_pop(tc);
    return (type_t){.kind = TY_FUNC, .sig = interned};
}

/* True when @p t is a STRUCT type check_seq_literal's drive-from-annotation
 * rule (below) may drive a literal's element type from — an ordinary
 * (non-generic) struct, or a generic struct actually INSTANTIATED with a
 * concrete type argument (`Box[int]`). False for the untyped-generic EDGE: a
 * bare generic name (`List[Box]`, no `[...]` given) leaves `elem`/`key` NULL,
 * the same NULL the checker uses everywhere as an "untyped, matches anything"
 * wildcard (see type_invariant_eq's own comment) — so driving from a bare
 * `Box` would let assignable() wave through a `Box[int]` AND a `Box[str]`
 * element side by side (each individually "assignable to untyped Box" via the
 * wildcard), silently defeating the very heterogeneity check this rule
 * bypasses for the concrete case. A non-generic struct has no such hole: its
 * `elem`/`key` are always NULL and assignable() still requires the same
 * `sdecl`. The same holds for an argument holding `any` (`G[List[any]]`, an
 * enclosing construction's parameter not bound yet): the elements' own join
 * names it. */
static bool
struct_drive_ok(type_t t)
{
    if (t.kind != TY_STRUCT || t.sdecl == NULL) {
        return false;
    }
    bool generic = velo_ast_decl_is_generic(t.sdecl);
    return !generic || (t.elem != NULL && !type_has_any(&t));
}

bool
tc_literal_elem_drives(type_t want)
{
    return want.kind == TY_SUM || want.kind == TY_PROTOCOL ||
           want.kind == TY_OPTIONAL || want.kind == TY_ERRUNION ||
           struct_drive_ok(want);
}

type_t
check_seq_literal(tc_t *tc, const velo_ast_node_t *node, type_t expected_elem)
{
    /* The element type is normally inferred bottom-up by folding the actual
     * element types (full types, so a list of lists / of structs keeps its
     * nesting) — a heterogeneous set then has no common type and
     * reject_any_literal reports it. An EMPTY literal takes the expected
     * element type from context (`xs: List[int] = []` is a List[int]), or
     * `any`.
     *
     * EXCEPTION: when the context element type is a SUM, PROTOCOL, or a
     * CONCRETE STRUCT (struct_drive_ok), that type DRIVES the literal instead.
     * A sum/protocol has proper members — a variant struct, a protocol
     * implementor — that are NOT its equal, so the join either collapses to
     * `any` (two different variants) or infers the variant (`List[Square]`),
     * and list elements are INVARIANT, so neither can build the `List[Shape]`
     * the annotation asks for. Driving from the sum/protocol makes
     * `List[Shape] = [Square(3), Circle(2)]` a `List[Shape]` directly, each
     * element checked for membership. A STRUCT slot is nullable exactly like a
     * sum/protocol slot (assignable's `from.kind == TY_NONE && to.kind ==
     * TY_STRUCT`), so the same problem hits `List[Node] = [Node(1), None]`:
     * None has no type to join with Node's, so without driving there is no
     * common type even though None fits the slot fine. Driving from the
     * struct accepts it the same way; struct_drive_ok
     * keeps this off the untyped-generic edge (see its own comment). This is
     * deliberately NOT done for scalars: an int element in a `List[float]`
     * stays a type error (write float literals) — list-element invariance,
     * see assignable. */
    bool drive = tc_literal_elem_drives(expected_elem);
    type_t elem = expected_elem;
    for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
        /* a stored result's element is expected at its ok half (an empty
         * literal learns its type there); an error is checked as itself */
        type_t want = expected_elem.kind == TY_ERRUNION && expected_elem.elem
                          ? *expected_elem.elem
                          : expected_elem;
        type_t e = check_expr_expected(tc, node->items.items[i], want);
        if (drive) {
            if (!assignable(e, expected_elem)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                        "element %zu of this literal is %s, which is not %s", i,
                        tn(e), tc_a(tn(expected_elem)));
            }
            /* an int into `float | None` widens first */
            mark_widen(node->items.items[i], e, expected_elem);
            /* elem stays the sum/protocol type. */
        } else {
            elem = join_literal_elem(tc, elem, e, i == 0);
        }
    }
    /* A float element type eagerly widens any int element, so the container
     * slot holds a float tag (Phase 2 of the de-box: every float-container
     * write is widened, matching the native backend's float slot). */
    if (elem.kind == TY_FLOAT) {
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *el = node->items.items[i];
            if (el->rtype != NULL && el->rtype->kind == VELO_LT_INT) {
                mark_widen(el, scalar(TY_INT), scalar(TY_FLOAT));
            }
        }
    }
    reject_any_literal(tc, node, elem, "elements");
    for (size_t i = 0; i < node->items.count; i++) {
        adopt_join_type(tc, node->items.items[i], elem);
        if (node->kind == VELO_AST_SET) {
            tc_check_key_insert(tc, node->items.items[i], elem, 0, true,
                                node->items.items[i]);
        }
    }
    /* THE INFERRED half of the Array fence. The annotation arm
     * (`List[Array[F32]]`) is fenced in ty_from_annotation; a LITERAL has no
     * annotation to fence, and `return [a]` from a task with an inferred
     * return type is how an Array reached a spawn boundary and heap-use-after-
     * freed (review, measured under ASan). The runtime belt is
     * lang_value_deepcopy's ARRAY arm; this is the DIAGNOSTIC, at the site
     * that actually built the container type. */
    return list_of(elem_ptr(tc, elem));
}

/* A tuple literal types PER POSITION — no join, heterogeneity welcome; the
 * arity is part of the resulting type. @p expected (a TY_TUPLE of the same
 * arity, or anything else = no context) supplies per-position context so a
 * sum/protocol position drives its element the way a driven list element does.
 * `()` has no type (there is no zero-tuple): a checker error. */
type_t
check_tuple_literal(tc_t *tc, const velo_ast_node_t *node, type_t expected)
{
    if (node->items.count == 0) {
        /* Emptiness is syntactic, not inference-dependent, so the rule is
         * TOTAL: it fires in every non-quiet check mode, not just the
         * recording pass (unlike the per-position ANY rejection below, which
         * follows reject_any_literal's recording-only discipline). */
        if (!tc->quiet && !tc->infer_pass && !tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "an empty tuple has no type — there is no zero-tuple; "
                    "use None or a struct");
        }
        return tuple_of(NULL);
    }
    if (node->items.count > TC_MAX_TUPLE_ARITY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a tuple is limited to %d elements", TC_MAX_TUPLE_ARITY);
        return tuple_of(NULL);
    }
    bool have_exp = expected.kind == TY_TUPLE && expected.elems != NULL &&
                    expected.nelems == node->items.count;
    const type_t *pos[TC_MAX_PARAMS];
    for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
        type_t exp_pos = have_exp && expected.elems[i] != NULL
                             ? *expected.elems[i]
                             : scalar(TY_ANY);
        type_t e = check_expr_expected(tc, node->items.items[i], exp_pos);
        bool drive = exp_pos.kind == TY_SUM || exp_pos.kind == TY_PROTOCOL ||
                     exp_pos.kind == TY_OPTIONAL;
        if (drive) {
            if (!assignable(e, exp_pos)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                        "element %zu of this tuple is %s, which is not %s", i,
                        tn(e), tc_a(tn(exp_pos)));
            }
            mark_widen(node->items.items[i], e, exp_pos);
            e = exp_pos; /* the position holds the sum/protocol/optional */
        } else if (tc->types != NULL && !tc->infer_pass && e.kind == TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                    "element %zu of this tuple has no type; the language "
                    "has no `any`",
                    i);
        }
        if (array_fence(tc, e, node->items.items[i], "a tuple position")) {
            return tuple_of(NULL); /* the inferred twin of the annotation arm */
        }
        pos[i] = elem_ptr(tc, e);
    }
    if (tc->failed) {
        return tuple_of(NULL);
    }
    return tuple_of_n(tc, pos, (uint32_t)node->items.count);
}

type_t
check_dict_literal(tc_t *tc, const velo_ast_node_t *node, type_t expected_key,
                   type_t expected_val)
{
    /* Infer key + value types by folding the entries; keys must be
     * hashable (hashable_key_ok). Values are checked against the expected
     * value type so a
     * lambda value infers. An empty `{}` takes the expected key/value from
     * context (`d: Dict[str, int] = {}` is a Dict[str,int], not Dict[any,any]),
     * or `any` with no expectation. items = k0,v0,k1,v1,…
     *
     * A sum/protocol expected VALUE type DRIVES the value type, exactly as in
     * check_seq_literal — `Dict[str, Shape] = {"a": Square(3), "b": Circle(2)}`
     * folds two variants that have no common type, and dict values are
     * invariant (a `Dict[str, Square]` is not a `Dict[str, Shape]`), so the
     * annotation must type it directly. Keys are never a sum/protocol; an
     * optional key (`Dict[str | None, V]`) drives the same way, since a None
     * key has no type of its own to fold. */
    bool drive_key = expected_key.kind == TY_OPTIONAL;
    bool drive_val =
        expected_val.kind == TY_SUM || expected_val.kind == TY_PROTOCOL ||
        expected_val.kind == TY_OPTIONAL || expected_val.kind == TY_ERRUNION;
    type_t key = expected_key;
    type_t val = expected_val;
    for (size_t i = 0; i + 1 < node->items.count && !tc->failed; i += 2) {
        type_t k = check_expr(tc, node->items.items[i]);
        type_t vwant = expected_val.kind == TY_ERRUNION && expected_val.elem
                           ? *expected_val.elem
                           : expected_val;
        type_t v = check_expr_expected(tc, node->items.items[i + 1], vwant);
        if (drive_key) {
            if (!assignable(k, expected_key)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                        "key %zu of this literal is %s, which is not %s", i / 2,
                        tn(k), tc_a(tn(expected_key)));
            }
            mark_widen(node->items.items[i], k, expected_key);
        } else {
            (void)hashable_key_ok(tc, k, node, "dict key");
            key = join_literal_elem(tc, key, k, i == 0);
        }
        if (drive_val) {
            if (!assignable(v, expected_val)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i + 1],
                        "value %zu of this literal is %s, which is not %s",
                        i / 2, tn(v), tc_a(tn(expected_val)));
            }
            mark_widen(node->items.items[i + 1], v, expected_val);
            /* val stays the sum/protocol type. */
        } else {
            val = join_literal_elem(tc, val, v, i == 0);
        }
    }
    /* Widen int values into a Dict[_,float] slot (Phase 2). */
    if (val.kind == TY_FLOAT) {
        for (size_t i = 1; i < node->items.count; i += 2) {
            const velo_ast_node_t *vn = node->items.items[i];
            if (vn->rtype != NULL && vn->rtype->kind == VELO_LT_INT) {
                mark_widen(vn, scalar(TY_INT), scalar(TY_FLOAT));
            }
        }
    }
    reject_any_literal(tc, node, key, "keys");
    reject_any_literal(tc, node, val, "values");
    for (size_t i = 0; i + 1 < node->items.count; i += 2) {
        adopt_join_type(tc, node->items.items[i], key);
        adopt_join_type(tc, node->items.items[i + 1], val);
        tc_check_key_insert(tc, node->items.items[i], key, 0, false,
                            node->items.items[i]);
    }
    return dict_of(elem_ptr(tc, key), elem_ptr(tc, val));
}

/* The ONE copy of "an empty literal takes the JOIN's type": a
 * container join (`{} if c else {"a": 1}`, `[{}, {"k": 2.5}]`,
 * `[(1, []), (2, ["q"])]`) types to the type_join of its arms / elements, but
 * an EMPTY literal inside an arm was recorded at check time with no element
 * type (`{}` -> Dict[any, any]) and kept it. Both backends read the node's own
 * recorded type -- the VM stamps MAKE_DICT/MAKE_LIST kinds from it (a string
 * key stored into a kind-less dict rendered as a null pointer), the C emitter
 * spells the empty literal's ctype from it -- so after a join the arm is
 * RESTAMPED with the join's type, walking the arm in step with the joined type
 * through nested literals, tuple positions and conditional arms. Recording pass
 * only (record_node_type is a no-op without a type table); idempotent on a
 * literal whose own type already is the join. Read by cond_expr_join and the
 * list/set/dict literal folds. */
void
adopt_join_type(tc_t *tc, const velo_ast_node_t *n, type_t t)
{
    if (tc->failed || tc->types == NULL || n == NULL || t.kind == TY_ANY) {
        return;
    }
    switch (n->kind) {
    case VELO_AST_LIST:
    case VELO_AST_SET:
        if (t.kind != (n->kind == VELO_AST_LIST ? TY_LIST : TY_SET) ||
            t.elem == NULL) {
            return;
        }
        record_node_type(tc, n, t);
        for (size_t i = 0; i < n->items.count; i++) {
            adopt_join_type(tc, n->items.items[i], *t.elem);
        }
        return;
    case VELO_AST_DICT:
        if (t.kind != TY_DICT || t.key == NULL || t.elem == NULL) {
            return;
        }
        record_node_type(tc, n, t);
        for (size_t i = 0; i + 1 < n->items.count; i += 2) {
            adopt_join_type(tc, n->items.items[i], *t.key);
            adopt_join_type(tc, n->items.items[i + 1], *t.elem);
        }
        return;
    case VELO_AST_TUPLE:
        if (t.kind != TY_TUPLE || t.elems == NULL ||
            t.nelems != n->items.count) {
            return;
        }
        record_node_type(tc, n, t);
        for (size_t i = 0; i < n->items.count; i++) {
            if (t.elems[i] != NULL) {
                adopt_join_type(tc, n->items.items[i], *t.elems[i]);
            }
        }
        return;
    case VELO_AST_COND:
        /* A container-typed join only: a scalar conditional keeps its own
         * recorded type (an int arm under a float join is marked widen_float
         * on the node, which the backends honour only while it still reads
         * int). */
        if (t.kind != TY_LIST && t.kind != TY_SET && t.kind != TY_DICT &&
            t.kind != TY_TUPLE) {
            return;
        }
        record_node_type(tc, n, t);
        adopt_join_type(tc, n->b, t);
        adopt_join_type(tc, n->c, t);
        return;
    case VELO_AST_CALL:
        if (t.kind == TY_SET && t.elem != NULL && is_bare_set_call(tc, n)) {
            record_node_type(tc, n, t);
        }
        return;
    default:
        return;
    }
}

/* An arm that is a name or a field read of type `T | None` beside a `T`
 * arm: its None test did not narrow it (a parameter's field, a field of a
 * view). Refused with the statement form's own hint (tc_optional_test_hint),
 * not as two unrelated types; any other arm (a call) keeps the join's
 * message. */
static bool
cond_optional_arm_fail(tc_t *tc, const velo_ast_node_t *node, type_t then_t,
                       type_t else_t)
{
    const velo_ast_node_t *arm = NULL;
    if (then_t.kind == TY_OPTIONAL && then_t.elem != NULL &&
        type_join(tc, *then_t.elem, else_t).kind != TY_ANY) {
        arm = node->b;
    } else if (else_t.kind == TY_OPTIONAL && else_t.elem != NULL &&
               type_join(tc, then_t, *else_t.elem).kind != TY_ANY) {
        arm = node->c;
    }
    if (arm == NULL ||
        (arm->kind != VELO_AST_IDENT && arm->kind != VELO_AST_ATTR)) {
        return false;
    }
    char hint[160];
    tc_optional_test_hint(arm, hint, sizeof hint);
    /* the hint is the advice: only the optional arm's type before it */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, arm, "the '%s' arm is %s%s",
            arm == node->b ? "then" : "else",
            tn(arm == node->b ? then_t : else_t), hint);
    return true;
}

/* The ONE copy of a conditional expression's arm rule (`X if C else Y`), read
 * by check_expr's VELO_AST_COND arm and by cond_expected_type
 * (check_expr_expected's COND arm, which first threads the expected type into
 * both arms, and joins only arms that join): the arms are joined with
 * type_join, the same primitive a return's fixpoint and a literal's element
 * inference already use; an unjoinable pair — including a bare `None` arm
 * against a non-`None`-typed other arm, exactly as for a list literal or a
 * return fixpoint — is a compile error, never a box; a caller who wants "T or
 * nothing" names a sum type that includes `None` explicitly, the same as
 * everywhere else in this checker. */
type_t
cond_expr_join(tc_t *tc, const velo_ast_node_t *node, type_t then_t,
               type_t else_t)
{
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    type_t joined = type_join(tc, then_t, else_t);
    if (joined.kind == TY_ANY && then_t.kind != TY_ANY &&
        else_t.kind != TY_ANY &&
        cond_optional_arm_fail(tc, node, then_t, else_t)) {
        return scalar(TY_ANY);
    }
    if (joined.kind == TY_ANY && then_t.kind != TY_ANY &&
        else_t.kind != TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a conditional expression's arms have incompatible "
                "types: 'then' is %s, 'else' is %s (X if C else Y needs "
                "one common type — name a sum type if the arms are "
                "genuinely different)",
                tn(then_t), tn(else_t));
        return scalar(TY_ANY);
    }
    /* An int arm joined to float is widened AT the arm: the VM
     * pushes whichever arm runs as-is, so an unwidened int arm would reach a
     * float slot as an int-tagged value (read as a denormal double). The
     * arm's own I2F is the same one a let / argument / return gets. */
    mark_widen(node->b, then_t, joined);
    mark_widen(node->c, else_t, joined);
    adopt_join_type(tc, node->b, joined);
    adopt_join_type(tc, node->c, joined);
    return joined;
}

/* A conditional expression's type in an EXPECTED-type context:
 * `s: Shape = Circle(n) if c else Square(n)`. Arms that do not join on their
 * own (two variants of a sum, a struct and a None-typed call) but are EACH
 * assignable to the expected type take that type, checked arm by arm against
 * it -- the conditional is then one value of the expected type, as each arm
 * alone would be in that position. Arms that DO join keep the join
 * (cond_expr_join, the one arm rule), so every program typed before is typed
 * the same. No expectation (TY_ANY) leaves the join's own diagnostic. The C
 * backend lowers each arm into the conditional's ctype (the VELO_AST_COND
 * arm of lower_native_expr; its gate cond_arm_ctype_ok). */
static type_t
cond_expected_type(tc_t *tc, const velo_ast_node_t *node, type_t then_t,
                   type_t else_t, type_t expected)
{
    if (!tc->failed && expected.kind != TY_ANY && then_t.kind != TY_ANY &&
        else_t.kind != TY_ANY && type_join(tc, then_t, else_t).kind == TY_ANY &&
        assignable(then_t, expected) && assignable(else_t, expected)) {
        mark_widen(node->b, then_t, expected);
        mark_widen(node->c, else_t, expected);
        return expected;
    }
    return cond_expr_join(tc, node, then_t, else_t);
}

/* A generic parameter, or a List/Set/Dict of bare ones: an expectation that
 * types a value exactly as the bare check does, so an armed argument's type
 * stands for it (tc_arm_checked_arg). */
static bool
expects_bare_var(const type_t *t)
{
    if (t->kind == TY_VAR) {
        return true;
    }
    if (t->kind != TY_LIST && t->kind != TY_SET && t->kind != TY_DICT) {
        return false;
    }
    return t->elem != NULL && t->elem->kind == TY_VAR &&
           (t->kind != TY_DICT || (t->key != NULL && t->key->kind == TY_VAR));
}

type_t
check_expr_expected(tc_t *tc, const velo_ast_node_t *node, type_t expected)
{
    tc->expr_checks++;
    type_t armed;
    if (tc->narmed != 0 && tc_take_checked_arg(tc, node, &armed)) {
        if (!type_has_any(&armed) &&
            (expects_bare_var(&expected) || assignable(armed, expected))) {
            return armed;
        }
    }
    /* `{}` in a shared slot: a new empty shared value (DEC-68-24). */
    type_t shared_t;
    if (tc_shared_ctor_expected(tc, node, expected, &shared_t) ||
        tc_served_ctor_expected(tc, node, expected, &shared_t)) {
        return shared_t;
    }
    /* These container/lambda fast paths do not go through the check_expr
     * recording wrapper, so they must record the node's resolved type
     * themselves — otherwise a list/dict/tuple literal in an annotated context
     * (`xs: List[int] = [1, 2]`) would carry no rtype and the C backend would
     * box it. */
    if (node->kind == VELO_AST_COND) {
        /* `X if C else Y` in an annotated context:
         * the expectation reaches BOTH arms, so a lambda or a container
         * literal in an arm infers from the context exactly as it would
         * outside the conditional (`f: (int) -> int = (lambda x: x + 1) if c
         * else (lambda x: x + 2)`). The condition's bool rule and the arms'
         * join stay the ONE copy in cond_expr_join / check_expr's own arm. */
        require_bool_cond(tc, check_expr(tc, node->a), node->a,
                          "a conditional expression's condition");
        tc_narrow_save_t sv; /* each arm on its edge (tc_narrow_enter) */
        tc_narrow_enter(tc, node->a, true, &sv);
        type_t then_t = check_expr_expected(tc, node->b, expected);
        tc_narrow_leave(tc, &sv);
        tc_narrow_enter(tc, node->a, false, &sv);
        type_t else_t = check_expr_expected(tc, node->c, expected);
        tc_narrow_leave(tc, &sv);
        type_t t = cond_expected_type(tc, node, then_t, else_t, expected);
        record_node_type(tc, node, t);
        return t;
    }
    /* A `T | None` slot expects its payload below: a literal or a bare
     * construction there takes T's element types (`xs: List[int] | None =
     * []`), and the caller's assignability check wraps it. */
    if (expected.kind == TY_OPTIONAL && expected.elem != NULL) {
        expected = *expected.elem;
    }
    /* A stored result's slot expects its ok half the same way (an error
     * value is checked as itself; assignability admits either). */
    if (expected.kind == TY_ERRUNION && expected.elem != NULL) {
        expected = *expected.elem;
    }
    if (node->kind == VELO_AST_LAMBDA && expected.kind == TY_FUNC &&
        expected.sig != NULL) {
        type_t t = check_lambda(tc, node, expected.sig);
        record_node_type(tc, node, t);
        return t;
    }
    /* Propagate the expected element / value type through a container literal
     * so a lambda inside it infers (`fns: List[(int) -> int] = [lambda x: x +
     * 1]`, `by_op: Dict[str, (int) -> int] = {"inc": lambda x: x + 1}`). */
    if (node->kind == VELO_AST_LIST && expected.kind == TY_LIST) {
        type_t t = check_seq_literal(tc, node, deref_or_any(expected.elem));
        record_node_type(tc, node, t);
        return t;
    }
    if (node->kind == VELO_AST_TUPLE && expected.kind == TY_TUPLE) {
        type_t t = check_tuple_literal(tc, node, expected);
        record_node_type(tc, node, t);
        return t;
    }
    /* A comprehension's element takes the slot's element type, as a list
     * literal's elements do (check_comprehension_expected); so does a
     * multi-`for` one's (check_flatten_expected). */
    type_t ct;
    if (check_flatten_expected(tc, node, expected, &ct)) {
        return ct;
    }
    if (check_comprehension_expected(tc, node, expected, &ct)) {
        return ct;
    }
    if (node->kind == VELO_AST_DICT && expected.kind == TY_DICT) {
        type_t t = check_dict_literal(tc, node, deref_or_any(expected.key),
                                      deref_or_any(expected.elem));
        record_node_type(tc, node, t);
        return t;
    }
    /* `{}` parses as an empty DICT — an empty SET has no spelling of its own
     * (see VELO_AST_SET in ast.h) — so a Set[T] expectation DISAMBIGUATES it:
     * the node is REWRITTEN into the empty SET literal the parser cannot
     * produce, the way the meta layer rewrites @typename into the STRING it
     * evaluates to. A KIND rewrite, because every backend dispatches on the
     * node kind — a type-only signal could never reach MAKE_SET /
     * velo_cgset_new. Deterministic (driven by the declared annotation, not by
     * inference order) and idempotent (the result IS an empty SET literal,
     * retyped by the branch below on any re-check of this shared AST), so it
     * is safe in the provisional pass too. A NON-empty dict against a Set[T]
     * stays the type error it was. */
    if (node->kind == VELO_AST_DICT && node->items.count == 0 &&
        expected.kind == TY_SET) {
        if (tc->shared_generic_default) {
            /* A generic's shared default: type it as
             * the set this instantiation expects, but leave the node a
             * DICT -- a rewrite here outlived this call, so a later
             * instantiation at a Dict saw a Set. The clone's own check
             * rewrites the clone's copy. */
            return set_of(elem_ptr(tc, deref_or_any(expected.elem)));
        }
        ((velo_ast_node_t *)node)->kind = VELO_AST_SET;
    }
    /* A non-empty set literal against a `Set[T | None]` is DRIVEN by the
     * optional, as a list literal is (a None element has no type of its own
     * to fold). */
    if (node->kind == VELO_AST_SET && node->items.count > 0 &&
        expected.kind == TY_SET && expected.elem != NULL &&
        expected.elem->kind == TY_OPTIONAL) {
        type_t lt = check_seq_literal(tc, node, *expected.elem);
        type_t t = set_of(lt.elem);
        record_node_type(tc, node, t);
        return t;
    }
    /* The empty set takes the annotated element type, like `[]` — there is
     * nothing to fold. Any other non-empty set literal is inferred
     * bottom-up. */
    if (node->kind == VELO_AST_SET && node->items.count == 0 &&
        expected.kind == TY_SET) {
        type_t t = set_of(elem_ptr(tc, deref_or_any(expected.elem)));
        record_node_type(tc, node, t);
        return t;
    }
    /* `set()` against a Set[T] expectation takes the annotated element type,
     * exactly like the empty literal above: the bare call
     * synthesises Set[<none>], and a backend that reads the element kind off
     * the node (MAKE_SET's elem_kind, which the struct-set dedup hook keys
     * on) would see no struct and refuse the first add as unhashable. */
    if (is_bare_set_call(tc, node) && expected.kind == TY_SET &&
        expected.elem != NULL) {
        type_t got = check_expr(tc, node);
        if (got.kind == TY_SET && got.elem == NULL) {
            got = set_of(elem_ptr(tc, deref_or_any(expected.elem)));
            record_node_type(tc, node, got);
        }
        return got;
    }
    /* `set(xs)`, `[...][i]` and `[...][i:j]` whose operand is an empty literal:
     * the expectation names the operand's element, re-checked once the
     * bottom-up type shows the hole (`g(set([]))`, `S([[]][0])`). */
    if (expected.elem != NULL && !type_has_any(&expected) &&
        !type_has_var(&expected)) {
        const velo_ast_node_t *operand = NULL;
        type_t want = expected;
        if (expected.kind == TY_SET && is_set_from_list_call(tc, node)) {
            operand = node->items.items[0];
            want = list_of(expected.elem);
        } else if (node->kind == VELO_AST_INDEX && node->a != NULL &&
                   node->a->kind == VELO_AST_LIST) {
            operand = node->a;
            want = list_of(elem_ptr(tc, expected));
        } else if (node->kind == VELO_AST_SLICE && node->a != NULL &&
                   node->a->kind == VELO_AST_LIST && expected.kind == TY_LIST) {
            operand = node->a; /* a slice is its operand's own type */
        }
        if (operand != NULL) {
            type_t got = check_expr(tc, node);
            if (!tc->failed && unnamed_container_kind(got) != TY_ANY &&
                assignable(got, expected)) {
                (void)check_expr_expected(tc, operand, want);
                got = expected;
                record_node_type(tc, node, got);
            }
            return got;
        }
    }
    /* `Chan()` / `Chan(N)` against a `Chan[T]` expectation takes the
     * expected element, exactly like `set()` above: the bare
     * construction synthesises Chan[<none>], an unresolved stamp a backend
     * would otherwise have to recover from the binding's annotation. */
    if (expected.kind == TY_CHAN && expected.elem != NULL &&
        !type_has_any(&expected) && !type_has_var(&expected) &&
        is_bare_chan_call(tc, node)) {
        type_t got = check_expr(tc, node);
        if (got.kind == TY_CHAN && got.elem == NULL && got.key == NULL &&
            !tc->failed) {
            got = expected; /* a request channel's reply type rides `key` */
            record_node_type(tc, node, got);
        }
        return got;
    }
    /* A generic struct construction against a `Name[...]` expectation:
     * the expectation binds a type parameter no argument fixes
     * (`o: Only[int] = Only([])`), so the construction is never typed with an
     * unbound parameter. Keyed on THIS node (check_struct_ctor reads it only
     * for the call it constructs); the previous key is restored for an
     * enclosing construction. */
    if (node->kind == VELO_AST_CALL && expected.kind == TY_STRUCT &&
        expected.sdecl != NULL && velo_ast_decl_is_generic(expected.sdecl) &&
        expected.elem != NULL) {
        const velo_ast_node_t *saved_node = tc->ctor_expect_node;
        type_t saved_t = tc->ctor_expect;
        tc->ctor_expect_node = node;
        tc->ctor_expect = expected;
        type_t got = check_expr(tc, node);
        tc->ctor_expect_node = saved_node;
        tc->ctor_expect = saved_t;
        return got;
    }
    return check_expr(tc, node);
}

/* Record eager int->float widening on @p node when an int value flows into a
 * float slot, an implicit widening the checker just accepted. The interpreters
 * convert the value at this node so the slot holds a float tag, matching the C
 * backend (a C `double` conversion). Applied at BOTH native-scalar sites (a
 * float local / param / struct field / return value) AND every float-CONTAINER
 * write path (a List[float]/Tuple[float]/Dict[_,float] literal element, an
 * append, a `xs[i]=`/`d[k]=` setitem, a `*args:float`/`**kwargs:float` element)
 * — the native backend now stores those as float slots, so widening the
 * interpreters to match is correct.
 * See velo_ast_node::widen_float. Const-cast to annotate the shared AST, like
 * record_node_type. */
void
mark_widen(const velo_ast_node_t *node, type_t from, type_t to)
{
    if (to.kind == TY_ERRUNION && to.elem != NULL) {
        to = *to.elem; /* an int returned as a `float ! E`'s ok value */
    }
    if (to.kind == TY_OPTIONAL && to.elem != NULL) {
        to = *to.elem; /* an int wrapping into `float | None` widens first */
    }
    if (node != NULL && from.kind == TY_INT && to.kind == TY_FLOAT) {
        ((velo_ast_node_t *)node)->widen_float = true;
    }
}
