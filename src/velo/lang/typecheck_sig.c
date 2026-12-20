/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_sig.c
 * @brief Signature-driven calls: constants, constructors and @native calls.
 *
 * Split out of typecheck.c (mechanical move, no logic changes): compile-time
 * CONSTANT references and constant-expression checks, struct CONSTRUCTOR calls
 * and field defaults, `@native` builtin calls and function-VALUE calls. Its
 * siblings: typecheck_sig_inst.c (generic INSTANTIATION records and type-shape
 * comparisons) and typecheck_sig_call.c (binding a call to a task SIGNATURE,
 * the builtin method and dunder rewrites, refinement `.of` calls, explicit
 * generic-instantiation calls); the seam is typecheck_sig_internal.h. See
 * typecheck.c's own top-of-file doc for the two-pass checker this file is a
 * satellite of.
 */

#include <stdbool.h>
#include <stdint.h> /* uintptr_t (a velo_ast_walk tag) */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"      /* velo_ast_fold_f2i, velo_ast_walk */
#include "velo/lang/cgstr.h"    /* the span core's parse (int/float literal) */
#include "velo/lang/dtype.h"    /* the dtype table (T2 checker half) */
#include "velo/lang/faultmsg.h" /* the float->int fault wording */
#include "velo/lang/formatlang.h" /* a literal format spec's verdict */
#include "velo/lang/mangle.h"     /* VELO_MANGLE_JOINT_MODULE */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/prelude.h" /* the list-comparison helper's spelling */
#include "velo/lang/string.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h" /* macro_charge_* */
#include "velo/lang/typecheck_shared.h"         /* tc_kind_is_shared */
#include "velo/lang/typecheck_sig_internal.h"

/* Replace a reference @p ref to the const @p cd with the const's VALUE, and
 * type the result.
 *
 * The value is cloned rather than shared: two references to one const must not
 * become two owners of one node, and the checker records an rtype per node.
 * The clone's shell is freed after its contents are moved onto @p ref. A ref
 * is NOT always childless — a dotted module-const reference (`math.pi`) is an
 * ATTR whose base the move would orphan — so the block below salvages the old
 * subtree into the expansion pool first. */
type_t
fold_const_ref(tc_t *tc, velo_ast_node_t *ref, const velo_ast_node_t *cd)
{
    if (!macro_charge_const_clone(tc, ref, cd->b)) {
        return scalar(TY_ANY);
    }
    velo_ast_node_t *val = velo_ast_clone(cd->b);
    if (val == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, ref, "out of memory");
        return scalar(TY_ANY);
    }
    uint32_t line = ref->line;
    uint32_t col = ref->col;
    uint16_t mod = ref->mod_id; /* the USE's module, not the const's */
    /* The move below overwrites @p ref WHOLESALE, so a ref with children — a
     * DOTTED const reference's base above all (`math` in `math.pi`) — would
     * orphan its old subtree: 344 B per folded module-const reference,
     * LSan-measured on a fresh instrumented compiler (one of the leaks that
     * kept codegen_parity_asan green only on stale trees). Freeing in place
     * is not safe against recorded references, so the orphans ride the
     * expansion pool — the same answer every splice in this file gives. The
     * old items/metas ARRAY blocks are freed directly (their nodes owned
     * above, the blocks referenced by nobody). */
    {
        /* Only `a` is ever populated here today (measured over the whole
         * corpus: b, c, items and metas are always empty for a const ref) —
         * the loops are FORWARD DEFENCE for whatever ref shape a widening
         * admits, covering everything the move overwrites. An own() failure
         * under OOM leaks that orphan and continues — drop_generics'
         * established arm (the clone appenders treat their own() as fatal,
         * but a clone is not yet linked anywhere; these orphans are). */
        velo_ast_node_t *pool = (velo_ast_node_t *)tc->program;
        velo_ast_node_t *olds[3] = {ref->a, ref->b, ref->c};
        for (size_t i = 0; i < 3; i++) {
            if (olds[i] != NULL && !velo_ast_own(pool, olds[i])) {
                break;
            }
        }
        for (size_t i = 0; i < ref->items.count; i++) {
            if (ref->items.items[i] != NULL &&
                !velo_ast_own(pool, ref->items.items[i])) {
                break;
            }
        }
        for (size_t i = 0; i < ref->metas.count; i++) {
            if (ref->metas.items[i] != NULL &&
                !velo_ast_own(pool, ref->metas.items[i])) {
                break;
            }
        }
        free((void *)ref->items.items);
        ref->items = (velo_ast_list_t){0};
        free((void *)ref->metas.items);
        ref->metas = (velo_ast_list_t){0};
    }
    *ref = *val; /* whole-struct move: val's children are ref's */
    free(val);   /* the shell only — never velo_ast_free */
    ref->mod_id = mod;
    velo_ast_stamp_position(ref, line, col);
    ref->named_decl = cd;
    /* Check the folded value the ordinary way. It is a literal (or a negated
     * one), so this is where its type comes from — and it must AGREE with the
     * const's annotation, which check_const_decl has already verified. */
    return check_expr(tc, ref);
}

/* True if a CALL is a type-conversion builtin (float/int/str) — whose result is
 * a pure, deterministic function of its arguments, so it is constant when they
 * are. Matched by the callee's NAME, and only when NOT shadowed: `float`/`int`/
 * `str` are not reserved names, so a user `task float` takes over the call, and
 * such a call is a task call — not constant. The `!sig_lookup` shadow test is
 * the same one check_call uses, and it needs the sig table — which is why the
 * const check runs after Pass 1. Deciding this by NAME (not the recorded call
 * kind `aux`) is deliberate: `aux` is written only by the RECORDING checker, so
 * a gate keyed on it would reject `float("inf")` under the plain checker and
 * the two entries would disagree. */
static bool
call_is_const_conv(const tc_t *tc, const velo_ast_node_t *e)
{
    static const char *const conv[] = {"float", "int", "str"};
    const velo_ast_node_t *callee = e->a;
    if (callee == NULL || callee->kind != VELO_AST_IDENT ||
        (!velo_ast_callee_is_pinned_builtin(callee) &&
         sig_lookup(tc, callee->text, callee->text_len) != NULL)) {
        return false;
    }
    for (size_t i = 0; i < sizeof conv / sizeof conv[0]; i++) {
        if (callee->text_len == strlen(conv[i]) &&
            memcmp(callee->text, conv[i], callee->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* A const's value is an expression, but a CONSTANT one: it must be knowable at
 * compile time, or "const" would be a lie — a CALL folded into each reference
 * site would run per use, and a bare name could reach a runtime binding out of
 * scope where it is cloned. Allow only the shapes a compile-time fold can
 * carry: scalar literals, references (an IDENT to another const, or a
 * module-qualified `mod.name` ATTR — the checker's fold turns both into
 * literals), the unary/binary operators over them, a type-conversion
 * builtin over constants (`float("inf")`), and an AGGREGATE literal
 * (list/set/dict/tuple) whose elements are themselves constant — folded as
 * the literal, so each use constructs a fresh value. Everything else — an
 * ordinary call, a comprehension, a lambda, an f-string — is rejected
 * HERE, before check_expr folds the references away and the structure is harder
 * to see. Distinguishing a conversion builtin from a same-named user task needs
 * the sig table (call_is_const_conv), so the const check runs after Pass 1.
 * Reports and returns false on the first offending node. */
typedef struct {
    tc_t *tc;
    const char *what;
    bool ok;
} const_expr_walk_t;

/* Is @p name the checker's own spelling of a call of the prelude's
 * `_list_cmp` (the rewrite of `a < b` on two lists), as minted
 * (`prelude___I___list_cmp`) or once monomorphized
 * (`prelude___M____list_cmp___G___...`)? */
static bool
call_of_list_cmp(const char *name, uint32_t len)
{
    static const char minted[] = VELO_PRELUDE_HELPER(list_cmp);
    static const char cloned[] =
        VELO_PRELUDE_MODULE VELO_MANGLE_JOINT_MODULE "_list_cmp";
    return (len == sizeof minted - 1 &&
            memcmp(name, minted, sizeof minted - 1) == 0) ||
           (len >= sizeof cloned - 1 &&
            memcmp(name, cloned, sizeof cloned - 1) == 0);
}

static void
require_const_expr_node(velo_ast_walk_t *walk, const velo_ast_node_t *e,
                        uintptr_t tag, void *ctx)
{
    (void)tag;
    const_expr_walk_t *w = ctx;
    switch (e->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_IDENT:
        return;
    case VELO_AST_UNARY:
        velo_ast_walk_push(walk, e->a, 0);
        return;
    case VELO_AST_BINARY:
        velo_ast_walk_push(walk, e->a, 0);
        velo_ast_walk_push(walk, e->b, 0);
        return;
    case VELO_AST_LIST:
    case VELO_AST_SET:
    case VELO_AST_DICT:
    case VELO_AST_TUPLE:
        /* An aggregate literal of constant elements (keys and values alike —
         * dict items alternate) is constant: the fold clones the LITERAL into
         * each reference, so a use constructs a fresh value exactly as
         * writing the literal there would (bind it to a local outside a hot
         * loop). A comprehension is its own node kind and stays rejected. */
        for (size_t i = 0; i < e->items.count; i++) {
            velo_ast_walk_push(walk, e->items.items[i], 0);
        }
        return;
    case VELO_AST_ATTR:
        /* `mod.name` — the base must itself be constant (a module IDENT is, a
         * `f().x` base is not). The attribute name is resolved by the fold. */
        velo_ast_walk_push(walk, e->a, 0);
        return;
    case VELO_AST_CALL:
        /* Only a type-conversion builtin, and only over constants — its
         * arguments must themselves be constant expressions. An ordinary task
         * or struct call is not constant and falls through to the default. */
        if (call_is_const_conv(w->tc, e)) {
            for (size_t i = 0; i < e->items.count; i++) {
                velo_ast_walk_push(walk, e->items.items[i], 0);
            }
            return;
        }
        /* fall through */
    default:
        if (e->kind == VELO_AST_CALL && e->a != NULL &&
            e->a->kind == VELO_AST_IDENT && e->a->text != NULL &&
            call_of_list_cmp(e->a->text, e->a->text_len)) {
            /* the checker's own rewrite of `a < b` on two lists */
            tc_fail(w->tc, VELO_ERROR_LANG_TYPE, e,
                    "%s must be a compile-time constant expression: "
                    "ordering two lists is a call into the prelude",
                    w->what);
            w->ok = false;
            velo_ast_walk_stop(walk);
            return;
        }
        velo_lang_meta_expr_t got;
        if (e->kind == VELO_AST_META && velo_lang_meta_expr(e, &got, NULL) &&
            got == VELO_LANG_META_EXPR_PARAM) {
            /* Not a whole value, so the fold left it: let check_meta_expr
             * say where an `@param` stands, rather than call it runtime. */
            return;
        }
        tc_fail(w->tc, VELO_ERROR_LANG_TYPE, e,
                "%s must be a compile-time constant expression (literals, "
                "other consts, operators, and conversions of them)",
                w->what);
        w->ok = false;
        velo_ast_walk_stop(walk);
        return;
    }
}

bool
require_const_expr(tc_t *tc, const velo_ast_node_t *e, const char *what)
{
    const_expr_walk_t w = {tc, what, true};
    if (velo_ast_walk(e, 0, require_const_expr_node, &w)) {
        w.ok = false;
    }
    return w.ok;
}

/* Reject a non-empty container literal whose folded element/key/value type @p t
 * (@p what names it) is TY_ANY: elements that share no common static type would
 * make a `…[any]`, which the fully-static language forbids — the fix is to make
 * them one type or use a sum type, never to infer `any`. An empty literal takes
 * its element type from context (an annotation), so count == 0 is exempt. Gated
 * exactly like the fully-static value-expression gate (the recording check, not
 * the provisional inference pass). */
void
reject_any_literal(tc_t *tc, const velo_ast_node_t *node, type_t t,
                   const char *what)
{
    if (tc->types != NULL && !tc->failed && !tc->infer_pass &&
        node->items.count > 0 && t.kind == TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "the %s of this literal have no common type — make them one "
                "type (or use a sum type); the language has no `any`",
                what);
    }
}

/* Whether argument @p a is a LAMBDA, or a container literal holding one at
 * any depth: a lambda's parameters type only from an expected
 * type, so against a parameter or field that mentions a type variable it is
 * checked after the other arguments bind what they can. */
static bool
arg_holds_lambda(const velo_ast_node_t *a, int depth)
{
    if (a == NULL || depth > 32) {
        return false;
    }
    if (a->kind == VELO_AST_LAMBDA) {
        return true;
    }
    if (a->kind != VELO_AST_LIST && a->kind != VELO_AST_SET &&
        a->kind != VELO_AST_DICT && a->kind != VELO_AST_TUPLE) {
        return false;
    }
    for (size_t i = 0; i < a->items.count; i++) {
        if (arg_holds_lambda(a->items.items[i], depth + 1)) {
            return true;
        }
    }
    return false;
}

static bool type_func_param_unresolved(const type_t *t, int depth);

/* Whether argument @p a AWAITS a binding: it is or holds --
 * through container literals and the arguments of a generic struct
 * construction -- a lambda or an EMPTY container literal, whose type comes
 * only from the binding the other arguments (or the expected type) make.
 * Such an argument over a parameter or field that mentions a type variable
 * is checked after the others: `f([[]], 3)`, `Holder(Only([]))` under `h:
 * Holder[int]`, `f(Only([]), 3)`. An argument that binds on its own
 * (`Only([1])`) is checked in position as before. */
bool
arg_awaits_binding(const tc_t *tc, const velo_ast_node_t *a, int depth)
{
    if (a == NULL || depth > 32) {
        return false;
    }
    if (a->kind == VELO_AST_LAMBDA) {
        return true;
    }
    if (a->kind == VELO_AST_LIST || a->kind == VELO_AST_SET ||
        a->kind == VELO_AST_DICT || a->kind == VELO_AST_TUPLE) {
        if (a->items.count == 0) {
            return true;
        }
    } else if (a->kind == VELO_AST_CALL && a->a != NULL &&
               a->a->kind == VELO_AST_IDENT) {
        const velo_ast_node_t *sd =
            struct_lookup(tc, a->a->text, a->a->text_len);
        if (!velo_ast_decl_is_generic(sd)) {
            return false;
        }
    } else {
        return false;
    }
    for (size_t i = 0; i < a->items.count; i++) {
        const velo_ast_node_t *e = a->items.items[i];
        if (e != NULL && e->kind == VELO_AST_KWARG) {
            e = e->a;
        }
        if (arg_awaits_binding(tc, e, depth + 1)) {
            return true;
        }
    }
    return false;
}

/* Whether a deferred argument @p a is READY against its substituted
 * parameter / field type @p pt: a lambda-holding one once every function
 * parameter position resolves (its body may still bind a return-only
 * parameter, `map1(lambda x: str(x), 7)`), any other once @p pt holds no
 * unbound position at all. */
bool
deferred_arg_ready(const velo_ast_node_t *a, const type_t *pt)
{
    return arg_holds_lambda(a, 0) ? !type_func_param_unresolved(pt, 0)
                                  : !type_has_any(pt) && !type_has_var(pt);
}

/* Whether substituted type @p t leaves a FUNCTION's parameter position
 * unresolved at any depth (an unbound type parameter, substituted to `any`):
 * a lambda checked against it would have no type for that parameter. The
 * readiness test of a deferred lambda-holding argument. */
static bool
type_func_param_unresolved(const type_t *t, int depth)
{
    if (t == NULL || depth > 32) {
        return false;
    }
    if (t->kind == TY_FUNC && t->sig != NULL) {
        for (int k = 0; k < t->sig->nparams; k++) {
            if (type_has_any(&t->sig->params[k]) ||
                type_has_var(&t->sig->params[k])) {
                return true;
            }
        }
        return type_func_param_unresolved(&t->sig->ret, depth + 1);
    }
    if (type_func_param_unresolved(t->elem, depth + 1) ||
        type_func_param_unresolved(t->key, depth + 1)) {
        return true;
    }
    if (t->kind == TY_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_func_param_unresolved(t->elems[i], depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

/* Field @p i's declared type, read in @p sdecl's own `[T, …]` scope. */
static type_t
ctor_field_type(tc_t *tc, const velo_ast_node_t *sdecl, size_t i)
{
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = sdecl->c; /* the struct's `[T, …]`; T -> a var */
    type_t ft = tc_field_type(tc, sdecl->items.items[i]);
    tc->tparam_scope = saved;
    return ft;
}

static bool
ctor_field_has_var(tc_t *tc, const velo_ast_node_t *sdecl, size_t i)
{
    type_t ft = ctor_field_type(tc, sdecl, i);
    return type_has_var(&ft);
}

/* Check construction argument @p i against its field and unify the field's
 * type variables with it. */
static void
ctor_bind_arg(tc_t *tc, const velo_ast_node_t *node,
              const velo_ast_node_t *sdecl, size_t i, tvar_binding_t *b,
              int *nb, bool *arg_bad)
{
    const velo_ast_node_t *f = sdecl->items.items[i];
    type_t ft = ctor_field_type(tc, sdecl, i);
    /* Substitute vars bound by earlier fields so a repeated var is checked
     * against its binding (like check_call); an unbound var -> `any`, so
     * the field still INFERS T from a concrete arg. */
    type_t pt = subst(tc, ft, b, *nb);
    /* Check the argument AGAINST the field's expected type (as check_call
     * does for a call arg), so an empty collection literal ({} / []) takes
     * the field's key/element/value type instead of an ambiguous default —
     * a bottom-up `check_expr` would type `Reg({})` as an unresolved dict
     * that the native backend then boxes. (scope not set.) */
    type_t arg = check_expr_expected(tc, node->items.items[i], pt);
    if (!assignable(arg, pt)) {
        *arg_bad = true;
        char hint[256];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                "field '%.*s' of '%.*s' expects %s, got %s%s", (int)f->text_len,
                f->text, (int)sdecl->text_len, sdecl->text, tn(pt), tn(arg),
                protocol_receiver_hint(arg, pt, hint, sizeof hint));
    } else {
        mark_widen(node->items.items[i], arg, pt);
    }
    unify(ft, arg, b, nb);
}

/* Check the DEFERRED lambda-holding arguments (bit i of @p pending) of a
 * generic construction: repeatedly the earliest whose function-parameter
 * positions the binding so far resolves, so a lambda whose RETURN binds a
 * parameter readies the next (`Tr(lambda x: str(x + 1), lambda s: len(s))`
 * with `g: (str) -> T` binding T for `f: (T) -> str`). One left
 * unready has no type source: refused by name. */
static void
ctor_bind_pending(tc_t *tc, const velo_ast_node_t *node,
                  const velo_ast_node_t *sdecl, uint32_t pending,
                  tvar_binding_t *b, int *nb, bool *arg_bad)
{
    bool progress = true;
    while (pending != 0 && progress && !tc->failed) {
        progress = false;
        for (size_t i = 0; i < node->items.count && i < 32 && !tc->failed;
             i++) {
            if ((pending & (1U << i)) == 0) {
                continue;
            }
            type_t pt = subst(tc, ctor_field_type(tc, sdecl, i), b, *nb);
            if (!deferred_arg_ready(node->items.items[i], &pt)) {
                continue;
            }
            pending &= ~(1U << i);
            ctor_bind_arg(tc, node, sdecl, i, b, nb, arg_bad);
            progress = true;
            break; /* restart: the earliest ready argument goes first */
        }
    }
    for (size_t i = 0;
         pending != 0 && i < node->items.count && i < 32 && !tc->failed; i++) {
        if ((pending & (1U << i)) == 0) {
            continue;
        }
        const velo_ast_node_t *a = node->items.items[i];
        if (a->kind == VELO_AST_LAMBDA && a->items.count > 0) {
            const velo_ast_node_t *p0 = a->items.items[0];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "cannot infer the type of lambda parameter '%.*s': its "
                    "type depends on a type parameter of '%.*s' that no other "
                    "argument fixes (annotate the binding, e.g. `x: "
                    "%.*s[int] = %.*s(...)`, or pass a typed function value)",
                    (int)p0->text_len, p0->text, (int)sdecl->text_len,
                    sdecl->text, (int)sdecl->text_len, sdecl->text,
                    (int)sdecl->text_len, sdecl->text);
            return;
        }
        ctor_bind_arg(tc, node, sdecl, i, b, nb, arg_bad);
    }
}

/* @ref type_holds_errunion (typecheck_errunion.h). */
bool
type_holds_errunion(const type_t *t, int depth)
{
    if (t == NULL || depth > 32) {
        return false;
    }
    if (t->kind == TY_ERRUNION) {
        return true;
    }
    if (t->kind == TY_FUNC && t->sig != NULL) {
        for (int i = 0; i < t->sig->nparams; i++) {
            if (type_holds_errunion(&t->sig->params[i], depth + 1)) {
                return true;
            }
        }
        return type_holds_errunion(&t->sig->ret, depth + 1);
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (type_holds_errunion(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return type_holds_errunion(t->elem, depth + 1) ||
           type_holds_errunion(t->key, depth + 1);
}

/* Whether @p t names type parameter @p v at any depth. */
static bool
type_mentions_tparam(const type_t *t, const velo_ast_node_t *v, int depth)
{
    if (t == NULL || depth > 32) {
        return false;
    }
    if (t->kind == TY_VAR) {
        return t->sdecl == v;
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (type_mentions_tparam(t->elems[i], v, depth + 1)) {
            return true;
        }
    }
    return type_mentions_tparam(t->elem, v, depth + 1) ||
           type_mentions_tparam(t->key, v, depth + 1);
}

/* THE RULE at a generic construction: once every argument (and
 * the expected type) has bound what it can, a type parameter still UNBOUND
 * would leave an unresolved type in the construction's stamp -- `Only([])`
 * typed with a wildcard `List` that two differently typed aliases both
 * accept. Refuse it with an annotation hint, as `xs = []` is (not in the
 * provisional inference pass, where a self-call's `any` return is not yet
 * resolved), and refuse a parameter bound to an error union (`Box(mk(3))`).
 * Otherwise re-check every empty literal, `set()` or `Chan()`
 * argument against the FINAL binding, so one typed before a later argument
 * bound its parameter (`Box([], 3)`) is not stamped with an unbound
 * element. A `set()` / `Chan()` whose parameter only the EXPECTED
 * type binds (@p expect_bound, bit t for parameter t: `b: Box[Chan[int]] =
 * Box(Chan())`) is refused: a generic does not infer from the expected type
 * through an untyped argument. */
static void
ctor_finish_binding(tc_t *tc, const velo_ast_node_t *node,
                    const velo_ast_node_t *sdecl, const tvar_binding_t *b,
                    int nb, uint32_t expect_bound)
{
    if (sdecl->c == NULL || tc->failed) {
        return;
    }
    for (size_t t = 0; t < sdecl->c->items.count; t++) {
        const velo_ast_node_t *v = sdecl->c->items.items[t];
        if (tparam_is_value(v)) {
            continue;
        }
        type_t got = binding_for(v, b, nb);
        if (type_has_any(&got) && !tc->infer_pass) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "cannot infer type parameter '%.*s' of '%.*s' from this "
                    "construction: no argument fixes it -- annotate the "
                    "binding (e.g. `x: %.*s[int] = %.*s(...)`)",
                    (int)v->text_len, v->text, (int)sdecl->text_len,
                    sdecl->text, (int)sdecl->text_len, sdecl->text,
                    (int)sdecl->text_len, sdecl->text);
            return;
        }
        /* No type parameter holds an error union (no clone could spell
         * one); a generic task's call refuses it the same way. */
        if (type_holds_errunion(&got, 0)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "generic struct '%.*s' cannot be instantiated with "
                    "'%.*s' = %s: a type parameter cannot hold an error "
                    "union",
                    (int)sdecl->text_len, sdecl->text, (int)v->text_len,
                    v->text, tn(got));
            return;
        }
    }
    for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (!is_unnamed_container_value(tc, a) ||
            !ctor_field_has_var(tc, sdecl, i)) {
            continue;
        }
        type_t ft = ctor_field_type(tc, sdecl, i);
        for (size_t t = 0; t < sdecl->c->items.count && t < 32 &&
                           !is_empty_container_literal(a);
             t++) {
            const velo_ast_node_t *v = sdecl->c->items.items[t];
            if ((expect_bound & (1U << t)) != 0 &&
                type_mentions_tparam(&ft, v, 0)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "cannot infer type parameter '%.*s' of '%.*s' from "
                        "this untyped argument: bind it to an annotated name "
                        "first (e.g. `c: Chan[int] = Chan()`)",
                        (int)v->text_len, v->text, (int)sdecl->text_len,
                        sdecl->text);
                return;
            }
        }
        type_t sft = subst(tc, ft, b, nb);
        if (!type_has_any(&sft)) {
            (void)check_expr_expected(tc, a, sft);
        }
    }
}

/* The enum a skipped field's default @p d names, when it is an enum member
 * (`Color.GREEN`, `m.Color.GREEN`), resolved in the struct's own module (a
 * default sees that module's names and no locals); else NULL. Name-table
 * lookups only, so it is type-independent like the rest of the rewrite. */
static const velo_ast_node_t *
ctor_default_enum(tc_t *tc, const velo_ast_node_t *sdecl,
                  const velo_ast_node_t *d)
{
    if (d->kind != VELO_AST_ATTR || d->a == NULL) {
        return NULL;
    }
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = sdecl->mod_id;
    const velo_ast_node_t *edecl = NULL;
    if (d->a->kind == VELO_AST_IDENT) {
        edecl = enum_lookup(tc, d->a->text, d->a->text_len);
    } else if (d->a->kind == VELO_AST_ATTR && d->a->a != NULL &&
               d->a->a->kind == VELO_AST_IDENT) {
        /* module_lookup, not tc_module_base: a default sees no caller
         * locals, which tc_module_base would consult. */
        int emod = module_lookup(tc, d->a->a->text, d->a->a->text_len);
        edecl = emod < 0
                    ? NULL
                    : module_member_enum(tc, emod, d->a->text, d->a->text_len);
    }
    tc->cur_mod = saved;
    if (edecl == NULL ||
        enum_member_lookup(edecl, d->text, d->text_len) == NULL) {
        return NULL;
    }
    return edecl;
}

/* Can a skipped field's default @p d be copied to the call site? Only a
 * literal: it names nothing (a default is checked in the struct's module)
 * and runs no code, so its place among the arguments is unobservable. An
 * enum member is copied too, but pre-resolved (ctor_default_enum). */
static bool
ctor_default_copyable(const velo_ast_node_t *d)
{
    switch (d->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
    case VELO_AST_STRING:
    case VELO_AST_BYTES:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
        return true;
    case VELO_AST_UNARY:
        return d->a != NULL &&
               (d->a->kind == VELO_AST_INT || d->a->kind == VELO_AST_FLOAT);
    default:
        return is_empty_container_literal(d);
    }
}

/* What evaluating a constructor argument can do, for the order check. */
enum ctor_arg_class {
    CTOR_ARG_INERT, /* neither effects nor observes (velo_ast_arg_is_inert) */
    CTOR_ARG_READ,  /* observes only: a field read `a.x.y` */
    CTOR_ARG_EFFECT /* may have an effect (a call, an index, an operator) */
};

/* The class of constructor argument @p n; a container literal takes its
 * items' widest class (`z=[1, 2]` is inert, `z=[a.x]` a read). */
static enum ctor_arg_class
ctor_arg_class(const velo_ast_node_t *n)
{
    if (n != NULL && n->kind == VELO_AST_KWARG) {
        n = n->a;
    }
    if (n == NULL || velo_ast_arg_is_inert(n)) {
        return CTOR_ARG_INERT;
    }
    if (n->kind == VELO_AST_ATTR) {
        const velo_ast_node_t *b = n;
        while (b->kind == VELO_AST_ATTR && b->a != NULL) {
            b = b->a;
        }
        return b->kind == VELO_AST_IDENT ? CTOR_ARG_READ : CTOR_ARG_EFFECT;
    }
    if (n->kind != VELO_AST_LIST && n->kind != VELO_AST_TUPLE &&
        n->kind != VELO_AST_SET && n->kind != VELO_AST_DICT) {
        return CTOR_ARG_EFFECT;
    }
    bool read = false;
    for (size_t i = 0; i < n->items.count; i++) {
        switch (ctor_arg_class(n->items.items[i])) {
        case CTOR_ARG_EFFECT:
            return CTOR_ARG_EFFECT;
        case CTOR_ARG_READ:
            read = true;
            break;
        case CTOR_ARG_INERT:
            break;
        }
    }
    return read ? CTOR_ARG_READ : CTOR_ARG_INERT;
}

/* Would running @p x and @p y in the other order than written be seen:
 * one may have an effect and the other is not inert? Two reads are not. */
static bool
ctor_args_order_matters(const velo_ast_node_t *x, const velo_ast_node_t *y)
{
    enum ctor_arg_class cx = ctor_arg_class(x);
    enum ctor_arg_class cy = ctor_arg_class(y);
    return (cx == CTOR_ARG_EFFECT && cy != CTOR_ARG_INERT) ||
           (cy == CTOR_ARG_EFFECT && cx != CTOR_ARG_INERT);
}

/* `P(y=2, x=1)`: rewrite a constructor's keyword arguments IN PLACE into
 * the positional form every later reader (the rest of check_struct_ctor,
 * both backends) handles: field order, a skipped defaulted field before
 * the last one written filled with a copy of its literal default, the
 * omitted trailing ones left to the default fill. Refused: an unknown or
 * repeated field, a missing required one, a positional argument after a
 * keyword, a skipped field whose default is not a literal, and an order
 * that would visibly run arguments in another order than written (Python
 * runs them as written). Marks the call kw_ctor: a one-field result is
 * still a field construction, never a conversion. Type-independent, so it
 * runs under a quiet probe too. False (and the error) when refused. */
static bool
ctor_keywords_to_fields(tc_t *tc, velo_ast_node_t *node,
                        const velo_ast_node_t *sdecl)
{
    size_t n = node->items.count;
    size_t first_kw = n;
    for (size_t i = 0; i < n; i++) {
        if (node->items.items[i]->kind == VELO_AST_KWARG) {
            first_kw = i;
            break;
        }
    }
    size_t nf = sdecl->items.count;
    if (first_kw == n || first_kw > nf) {
        return true; /* no keyword, or the count error says it */
    }
    velo_ast_node_t **val = (velo_ast_node_t **)calloc(nf, sizeof *val);
    size_t *src = calloc(nf, sizeof *src);
    if (val == NULL || src == NULL) {
        free((void *)val);
        free(src);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < first_kw; i++) {
        val[i] = node->items.items[i];
        src[i] = i;
    }
    for (size_t i = first_kw; ok && i < n; i++) {
        velo_ast_node_t *kw = node->items.items[i];
        if (kw->kind != VELO_AST_KWARG) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "a positional argument cannot follow a keyword argument");
            ok = false;
            break;
        }
        size_t j = 0;
        while (j < nf && !(sdecl->items.items[j]->text_len == kw->text_len &&
                           memcmp(sdecl->items.items[j]->text, kw->text,
                                  kw->text_len) == 0)) {
            j++;
        }
        if (j == nf) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "struct '%.*s' has no field '%.*s'", (int)sdecl->text_len,
                    sdecl->text, (int)kw->text_len, kw->text);
            ok = false;
        } else if (val[j] != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "multiple values for field '%.*s' of struct '%.*s'",
                    (int)kw->text_len, kw->text, (int)sdecl->text_len,
                    sdecl->text);
            ok = false;
        } else {
            val[j] = kw;
            src[j] = i;
        }
    }
    size_t last = 0; /* one past the last field written */
    for (size_t j = 0; j < nf; j++) {
        last = val[j] != NULL ? j + 1 : last;
    }
    for (size_t j = 0; ok && j < nf; j++) {
        const velo_ast_node_t *fd = sdecl->items.items[j];
        if (val[j] != NULL || (j >= last && fd->b != NULL)) {
            continue;
        }
        if (fd->b == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "struct '%.*s' needs field '%.*s'", (int)sdecl->text_len,
                    sdecl->text, (int)fd->text_len, fd->text);
            ok = false;
        } else if (!ctor_default_copyable(fd->b) &&
                   ctor_default_enum(tc, sdecl, fd->b) == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "keyword construction of '%.*s' cannot skip field '%.*s': "
                    "its default is not a literal or an enum member; pass it",
                    (int)sdecl->text_len, sdecl->text, (int)fd->text_len,
                    fd->text);
            ok = false;
        }
    }
    /* Field order runs the arguments; a pair written the other way round
     * whose order can be seen is refused (a task call reorders through
     * temporaries instead; this rewrite has no statement to put them in). */
    for (size_t a = 0; ok && a < nf; a++) {
        for (size_t b = a + 1; ok && b < nf; b++) {
            if (val[a] != NULL && val[b] != NULL && src[a] > src[b] &&
                ctor_args_order_matters(val[a], val[b])) {
                const velo_ast_node_t *fa = sdecl->items.items[a];
                const velo_ast_node_t *fb = sdecl->items.items[b];
                tc_fail(tc, VELO_ERROR_LANG_TYPE, val[a],
                        "the arguments for fields '%.*s' and '%.*s' of '%.*s' "
                        "would run in field order, not as written: write "
                        "'%.*s' first, or bind the values to names first",
                        (int)fa->text_len, fa->text, (int)fb->text_len,
                        fb->text, (int)sdecl->text_len, sdecl->text,
                        (int)fa->text_len, fa->text);
                ok = false;
            }
        }
    }
    velo_ast_node_t **items = NULL;
    if (ok) {
        items = (velo_ast_node_t **)calloc(last > 0 ? last : 1, sizeof *items);
        if (items == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            ok = false;
        }
    }
    for (size_t j = 0; ok && j < last; j++) {
        if (val[j] == NULL) {
            const velo_ast_node_t *dflt = sdecl->items.items[j]->b;
            if (!macro_charge_default_check(tc, node, dflt)) {
                ok = false;
                continue;
            }
            items[j] = velo_ast_clone(dflt);
            if (items[j] == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
                ok = false;
                continue;
            }
            const velo_ast_node_t *edecl = ctor_default_enum(tc, sdecl, dflt);
            if (edecl != NULL) {
                /* Resolved here, in the struct's module: the call site never
                 * looks the names up (check_expr_attr's first arm). */
                items[j]->aux = VELO_AST_ATTR_ENUM_MEMBER;
                items[j]->resolved_decl = edecl;
                items[j]->derived = true;
            }
        }
    }
    if (!ok) {
        for (size_t j = 0; items != NULL && j < last; j++) {
            velo_ast_free(items[j]);
        }
        free((void *)items);
        free((void *)val);
        free(src);
        return false;
    }
    for (size_t j = 0; j < last; j++) {
        velo_ast_node_t *v = val[j];
        if (v == NULL) {
            continue; /* the copied default */
        }
        if (v->kind == VELO_AST_KWARG) {
            items[j] = v->a; /* the value leaves its keyword shell */
            v->a = NULL;
            velo_ast_free(v);
        } else {
            items[j] = v;
        }
    }
    free((void *)node->items.items);
    node->items.items = items;
    node->items.count = last;
    node->items.cap = last > 0 ? last : 1;
    node->kw_ctor = true;
    free((void *)val);
    free(src);
    return true;
}

/* Construct a struct: `Name(field0, field1, …)`, one positional argument per
 * field in declaration order, each checked against the field's declared type;
 * keyword arguments are first rewritten into that form
 * (ctor_keywords_to_fields).
 */
type_t
check_struct_ctor(tc_t *tc, const velo_ast_node_t *node,
                  const velo_ast_node_t *sdecl)
{
    if (sdecl->flag) { /* an opaque @extern handle */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "cannot construct '%.*s': it is an opaque '@extern' handle — "
                "obtain one from an '@extern' function",
                (int)sdecl->text_len, sdecl->text);
        return struct_type(sdecl);
    }
    /* A `_`-private field: a keyword naming it is refused, and so is a
     * positional argument, which writes the fields in order. A rewritten
     * keyword constructor (kw_ctor) was asked at its first check. */
    bool positional = false;
    for (size_t i = 0; !node->kw_ctor && i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (a->kind != VELO_AST_KWARG) {
            positional = true;
        } else if (!tc_field_reachable(tc, a, sdecl, a->text, a->text_len)) {
            return struct_type(sdecl);
        }
    }
    if (!ctor_keywords_to_fields(tc, (velo_ast_node_t *)node, sdecl)) {
        return struct_type(sdecl);
    }
    size_t nf = sdecl->items.count;
    /* Fields with defaults form a trailing run (check_field_defaults enforces
     * it), so the first defaulted field marks the required count: a
     * constructor may supply anywhere from `nreq` to `nf` arguments, and the
     * omitted trailing fields take their defaults.
     *
     * COMPUTED BEFORE THE CONVERSION HOOK, because that hook's precedence rule
     * needs it: whether a ONE-argument call is already a legal field
     * construction is a question about the ADMITTED ARITY RANGE, not about the
     * field count. */
    size_t nreq = nf;
    for (size_t i = 0; i < nf; i++) {
        if (sdecl->items.items[i]->b != NULL) {
            nreq = i;
            break;
        }
    }
    /* A DERIVED-PAIR CONVERSION: `X(b)` where b is a
     * Base, or `Base(x)` where x is an X. Decided here, before the field
     * machinery, because it is a different call — and it yields to that
     * machinery whenever the same spelling is already a legal field
     * construction (the precedence rule, inside). */
    if (node->items.count == 1 && !node->kw_ctor &&
        !is_empty_container_literal(node->items.items[0])) {
        type_t r = scalar(TY_ANY);
        if (check_invariant_conversion(tc, node, sdecl, nf, nreq, &r)) {
            return r;
        }
        if (tc->failed) {
            return struct_type(sdecl);
        }
    }
    if (positional && !tc_struct_ctor_reachable(tc, node, sdecl)) {
        return struct_type(sdecl);
    }
    if (node->items.count > nf || node->items.count < nreq) {
        if (nreq == nf) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "struct '%.*s' has %zu field(s), got %zu",
                    (int)sdecl->text_len, sdecl->text, nf, node->items.count);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "struct '%.*s' takes %zu to %zu argument(s), got %zu",
                    (int)sdecl->text_len, sdecl->text, nreq, nf,
                    node->items.count);
        }
        return struct_type(sdecl);
    }
    /* An omitted trailing field takes its default, which the VM compiles
     * inline at every construction: each is charged to the per-compile
     * budget, as a task call's omitted default is. */
    for (size_t i = node->items.count; i < nf; i++) {
        if (!macro_charge_default_check(tc, node, sdecl->items.items[i]->b)) {
            return struct_type(sdecl);
        }
    }
    /* For a generic struct, infer its type arguments from the field arguments:
     * unify each (var-bearing) field type against the argument type. Only the
     * SUPPLIED fields are looped; an omitted field has a default (a concrete
     * type, no var), so the supplied args still determine every type var.
     * b comes from tc's binding-scratch pool; popped once its
     * last use (the generic-instantiation block below) ends. */
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    int nb = 0;
    /* Whether any argument failed its field's type, tracked LOCALLY rather
     * than read back off `tc->failed` — see the invariant rewrite's guard at
     * the end of this function for why that difference is load-bearing. */
    bool arg_bad = false;
    /* An argument that is (or holds, through container literals) a LAMBDA for
     * a field over a type parameter is checked AFTER the others: its
     * parameters type only from the binding the other arguments make, exactly
     * as check_task_sig_call defers one. */
    uint32_t pending = 0;
    uint32_t expect_bound = 0;
    for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
        if (sdecl->c != NULL && i < 32 &&
            arg_awaits_binding(tc, node->items.items[i], 0) &&
            ctor_field_has_var(tc, sdecl, i)) {
            pending |= 1U << i;
            continue;
        }
        ctor_bind_arg(tc, node, sdecl, i, b, &nb, &arg_bad);
    }
    /* THE EXPECTED TYPE binds what no argument did: `o:
     * Only[int] = Only([])`. Only a parameter still UNBOUND takes it -- an
     * argument's own binding always wins, so no construction that already
     * inferred changes type. */
    if (tc->ctor_expect_node == node && tc->ctor_expect.sdecl == sdecl &&
        sdecl->c != NULL) {
        const type_t *ex[2] = {tc->ctor_expect.elem, tc->ctor_expect.key};
        /* bit t: parameter t took the expectation (ctor_finish_binding) */
        for (size_t t = 0; t < sdecl->c->items.count && t < 2; t++) {
            const velo_ast_node_t *v = sdecl->c->items.items[t];
            type_t cur = binding_for(v, b, nb);
            /* An optional expectation also takes a parameter bound to None
             * or to exactly its payload (`b: Box[int | None] = Box(None)`;
             * an int into `float | None` stays refused, as into `float`). */
            bool widens = ex[t] != NULL && ex[t]->kind == TY_OPTIONAL &&
                          (cur.kind == TY_NONE || type_same(&cur, ex[t]->elem));
            if (ex[t] != NULL && !type_has_any(ex[t]) && !type_has_var(ex[t]) &&
                (type_has_any(&cur) || widens) && nb < TC_MAX_PARAMS) {
                tvar_binding_t *slot = NULL;
                for (int k = 0; k < nb; k++) {
                    if (b[k].var == v) {
                        slot = &b[k];
                    }
                }
                if (slot == NULL) {
                    slot = &b[nb++];
                    slot->var = v;
                }
                slot->bound = *ex[t];
                expect_bound |= 1U << t;
            }
        }
    }
    ctor_bind_pending(tc, node, sdecl, pending, b, &nb, &arg_bad);
    /* A field holding a function over a type parameter (directly, in a
     * container, or one generic struct down) where NO argument bound that
     * parameter (`Only([])` for `fs: List[(T) -> int]`, `Outer(None)` for
     * `i: Inner[T]`) would leave an `(any) -> int`
     * wildcard in the field's type, which two differently typed aliases both
     * accept: refuse it at the construction (a named refusal; the general
     * unbound-parameter one below covers every other field). */
    for (size_t i = 0; i < nf && !tc->failed && !arg_bad; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = sdecl->c;
        type_t ft = tc_field_type(tc, f);
        tc->tparam_scope = saved;
        const velo_ast_node_t *seen[8];
        int nseen = 0;
        if (sdecl->c == NULL ||
            !type_holds_func_over_param(tc, &ft, seen, &nseen)) {
            continue;
        }
        type_t sft = subst(tc, ft, b, nb);
        if (type_has_any(&sft)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "field '%.*s' of '%.*s' is a function type over a type "
                    "parameter that no argument binds (%s); pass an argument "
                    "that fixes it (bind a typed empty list first: `fs: "
                    "List[(int) -> int] = []`)",
                    (int)f->text_len, f->text, (int)sdecl->text_len,
                    sdecl->text, tn(ft));
        }
    }
    if (!arg_bad) {
        ctor_finish_binding(tc, node, sdecl, b, nb, expect_bound);
    }
    type_t r = struct_type(sdecl);
    if (sdecl->c != NULL && sdecl->c->items.count >= 1) {
        /* THE SECOND point at which a type argument becomes concrete — the
         * annotation arm in ty_from_annotation is the first, and the fence has
         * to stand at both or `Box(Array[F32](2))` (inferred, never spelled)
         * slips past the spelled `b: Box[Array[F32]]`. Nothing UNSAFE gets
         * through here on its own (every way such a box could CROSS needs an
         * annotation somewhere, and those are fenced); this is the arm that
         * keeps the rule one rule — an Array is not a struct's field, generic
         * or not. */
        for (size_t t = 0; t < sdecl->c->items.count && t < 2; t++) {
            if (array_fence(tc, binding_for(sdecl->c->items.items[t], b, nb),
                            node, "a generic struct's type argument")) {
                /* Pop the binding level pushed above: this refusal is an
                 * early return, and a leaked level aborted the Debug
                 * checker's exit assert. */
                tc_bindings_pop(tc);
                return r;
            }
        }
        r.elem = elem_ptr(tc, binding_for(sdecl->c->items.items[0], b, nb));
        if (sdecl->c->items.count >= 2) {
            r.key = elem_ptr(tc, binding_for(sdecl->c->items.items[1], b, nb));
        }
        /* The other point where a monomorphized struct's instantiation is
         * FORMED (the first is an annotation): record it, and this CALL as the
         * use to retarget (`Box(7)` must name `Box__int`). */
        if (!tc->failed) {
            type_t tuple[2];
            int nt = 0;
            for (size_t t = 0; t < sdecl->c->items.count && nt < 2; t++) {
                tuple[nt++] = binding_for(sdecl->c->items.items[t], b, nb);
            }
            record_struct_binding(tc, node, sdecl, tuple, nt, true);
        }
    }
    tc_bindings_pop(tc);
    /* AN INVARIANT-CARRYING STRUCT IS CONSTRUCTED THROUGH A CHECK,
     * and this is the ONE place both spellings of a construction
     * meet — the flat `Range(a, b)` and the dotted `m.Range(a, b)` each reach
     * here, so hooking the two call sites separately would be two chances to
     * diverge over one rule.
     *
     * `op` MARKS THE RAW CONSTRUCTION the minted constructor makes of its own
     * struct, which must not be rewritten into a call to itself. The mark is
     * UNFORGEABLE: the parser builds every CALL node through new_node, which
     * calloc's `op` to zero and never assigns it for a call, so no source text
     * produces a marked node — and it survives into the AST, which is what
     * makes the exemption hold on the second check of the same tree as well as
     * the first.
     *
     * `arg_bad` IS NOT `tc->failed`, and the gap between them is a real
     * user-facing defect. Under the QUIET return-inference pre-pass `tc_fail`
     * is a no-op, so `tc->failed` stays clear over a mistyped construction —
     * and the rewrite then fired, replacing the callee with the minted task.
     * The authoritative pass afterwards saw an ordinary task call and reported
     * against the SYNTHESIZED signature: MEASURED, an unannotated task
     * returning `Range("x", 2)` said "argument 'p0___I___arg' of
     * 'Range___I___new0' expects int, got str" — two names that appear in no
     * source file. Keeping the construction RAW when an argument did not fit
     * lets the real pass re-enter this function and report the field-level
     * message it already has.
     *
     * NOT gated on `!tc->quiet` instead: the pre-pass must still be told that
     * a well-typed construction is `T ! RefineError`, or the return-inference
     * fixpoint takes a wrong provisional from it. */
    if (!tc->failed && !arg_bad && struct_invariant(sdecl) != NULL &&
        node->op != VELO_TOK_KW_STRUCT) {
        return check_invariant_ctor_call(tc, node, sdecl, r);
    }
    return r;
}

/* See typecheck_internal.h. */
void
type_empty_list_default(tc_t *tc, const velo_ast_node_t *dflt, type_t declared)
{
    if (dflt != NULL && dflt->kind == VELO_AST_LIST && dflt->items.count == 0 &&
        declared.kind == TY_LIST) {
        record_node_type(tc, dflt, declared);
    }
}

/* velo_ast_walk step: record the first lambda in @p ctx and stop. */
static void
first_lambda_step(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag,
                  void *ctx)
{
    if (n->kind == VELO_AST_LAMBDA) {
        *(const velo_ast_node_t **)ctx = n;
        velo_ast_walk_stop(w);
        return;
    }
    velo_ast_walk_push_children(w, n, tag);
}

/* Validate a struct's field DEFAULTS, mirroring a task's parameter defaults
 * (check_task): a default must be assignable to its field's type, and a
 * default-less field cannot follow a defaulted one — so the defaulted fields
 * form a trailing run, and omitting a trailing constructor argument fills them
 * (check_struct_ctor). Runs for EVERY struct (method-less ones too), which is
 * why it is not folded into the method-body pass. The default expr is checked
 * in the struct's OWN module and type-param scope (a default like `Priv(0)`
 * names types visible where the struct is written), with no fields in scope (a
 * default cannot reference another field), exactly as a param default is
 * checked with no params in scope. */
void
check_field_defaults(tc_t *tc, const velo_ast_node_t *sdecl)
{
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = sdecl->mod_id;
    const velo_ast_node_t *saved_scope = tc->tparam_scope;
    tc->tparam_scope = sdecl->c;
    tc->nsyms = 0; /* fresh scope: a default sees no fields */
    bool seen_default = false;
    for (size_t i = 0; i < sdecl->items.count && !tc->failed; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (f->b != NULL) {
            seen_default = true;
            bool saved_in_default = tc->in_default;
            tc->in_default = true;
            type_t ft = tc_field_type(tc, f);
            /* A field default holds no lambda: the capture plan walks task
             * and method bodies only, so the VM could not build one. */
            const velo_ast_node_t *lam = NULL;
            if (velo_ast_walk(f->b, 0, first_lambda_step, (void *)&lam)) {
                tc->in_default = saved_in_default;
                tc_fail(tc, VELO_ERROR_LANG_TYPE, lam,
                        "a struct field's default cannot hold a lambda (field "
                        "'%.*s'); pass the value to the constructor",
                        (int)f->text_len, f->text);
                break;
            }
            /* A container field over a type parameter takes no default yet:
             * the default is built once for every instantiation, and the VM
             * does not give that one container its instantiation's element
             * kind (a List renders its elements wrong, a Set refuses them). */
            if ((ft.kind == TY_LIST || ft.kind == TY_SET ||
                 ft.kind == TY_DICT) &&
                type_has_var(&ft)) {
                tc->in_default = saved_in_default;
                tc_fail(tc, VELO_ERROR_LANG_TYPE, f,
                        "field '%.*s' (%s) cannot have a default yet: a List, "
                        "Set or Dict over a type parameter (gitea #1543); "
                        "pass one to the constructor",
                        (int)f->text_len, f->text, tn(ft));
                break;
            }
            /* The field type is the default's EXPECTED type, as a
             * parameter's is (check_task): an empty `{}` / `set()` takes its
             * element types from it, and a `{}` in a shared slot is refused
             * as a default rather than typed as a plain Dict. */
            type_t dt = check_expr_expected(tc, f->b, ft);
            tc->in_default = saved_in_default;
            if (!tc->failed && !assignable(dt, ft)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, f,
                        "default for field '%.*s' is %s, not %s",
                        (int)f->text_len, f->text, tn(dt), tn(ft));
            } else {
                mark_widen(f->b, dt, ft);
                type_empty_list_default(tc, f->b, ft);
            }
        } else if (seen_default) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, f,
                    "field '%.*s' without a default cannot follow a defaulted "
                    "field",
                    (int)f->text_len, f->text);
        }
    }
    tc->tparam_scope = saved_scope;
    tc->cur_mod = saved_mod;
}

/* A fallible native's `<ok> ! <Ambient>` union (FILE_EU: File ! IoError;
 * SOCKET_EU: Socket ! IoError; the *_EU_STR conversions: int/float !
 * ValueError), against the named ambient synthesized decl. Split from
 * native_ret_type so the fixed-kind map stays tc-free. */
type_t
native_ret_eu(tc_t *tc, const velo_ast_node_t *at, ty_kind_t ok,
              const char *ename, const char *ef0)
{
    return native_ret_eu_of(tc, at, scalar(ok), ename, ef0);
}

/* @ref native_ret_eu_of (typecheck_errunion.h). */
type_t
native_ret_eu_of(tc_t *tc, const velo_ast_node_t *at, type_t ok,
                 const char *ename, const char *ef0)
{
    const velo_ast_node_t *io = ambient_error_decl(tc, at, ename, ef0);
    if (io == NULL) {
        return scalar(TY_ANY); /* tc->failed set */
    }
    const type_t *okp = intern(tc, ok);
    if (okp == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return scalar(TY_ANY);
    }
    return (type_t){.kind = TY_ERRUNION, .elem = okp, .sdecl = io};
}

/* A native's declared return type. SAME_NUM (abs/min/max) is int only if every
 * argument was int (@p all_int), else float — the one case that needs the args;
 * the rest are fixed by the row. The single source of the native→return-type
 * map, shared by check_native_call and the built-in-method quiet path
 * (FILE_EU is handled by the callers via native_ret_eu — it needs tc). */
type_t
native_ret_type(const velo_lang_native_t *nf, bool all_int)
{
    switch (nf->ret_kind) {
    case VELO_NAT_RET_INT:
        return scalar(TY_INT);
    case VELO_NAT_RET_FLOAT:
        return scalar(TY_FLOAT);
    case VELO_NAT_RET_STR:
        return scalar(TY_STRING);
    case VELO_NAT_RET_BOOL:
        return scalar(TY_BOOL);
    case VELO_NAT_RET_NONE:
        return scalar(TY_NONE);
    case VELO_NAT_RET_FILE:
        return scalar(TY_FILE);
    case VELO_NAT_RET_FILE_EU:
    case VELO_NAT_RET_SOCKET_EU:
    case VELO_NAT_RET_INT_EU_IO:
        /* The callers route these through native_ret_eu (it needs tc); a
         * miss here would silently type the union as its ok half.
         * VELO_NAT_RET_INT_EU_IO (sock_write, and its bytes twin's own
         * row sock_write_bytes) is routed by the sock_read/sock_write
         * special-form block, not check_native_call -- this
         * arm exists so the switch stays exhaustive under -Wswitch, not
         * because that path is reachable. */
        return scalar(TY_ANY);
    case VELO_NAT_RET_INT_EU_STR:
        /* The str-overload union is the CALLER's special case (it needs
         * tc + the arg type); every other overload is a plain scalar. */
        return scalar(TY_INT);
    case VELO_NAT_RET_FLOAT_EU_STR:
        return scalar(TY_FLOAT);
    case VELO_NAT_RET_SOCKET:
        return scalar(TY_SOCKET);
    case VELO_NAT_RET_CHAR:
        return scalar(TY_CHAR);
    case VELO_NAT_RET_BYTES:
        return scalar(TY_BYTES);
    case VELO_NAT_RET_RECV:           /* typed by tc_set_bulk_call */
    case VELO_NAT_RET_ARRAY:          /* typed by check_array_static_call */
    case VELO_NAT_RET_DECLARED_ARRAY: /* typed by its declaration */
        return scalar(TY_ANY);
    default: /* SAME_NUM */
        return scalar(all_int ? TY_INT : TY_FLOAT);
    }
}

/* format(value, "spec") with a LITERAL spec (an f-string `{x:spec}` hole
 * desugars to exactly this): the spec is decided at compile time, by the
 * very function the render calls first (velo_lang_format_spec_ok,
 * formatlang.c), so a spec the checker passes is one the runtime accepts for
 * that value kind (DEC-533-6). A runtime spec, or a value of no static
 * kind, is left to the render's fault. */
static void
check_literal_format_spec(tc_t *tc, const velo_ast_node_t *node,
                          const velo_lang_native_t *nf, type_t arg0)
{
    if (tc->failed || nf->arg_kind != VELO_NAT_ARG_FORMAT_SPEC ||
        node->items.count != 2 ||
        node->items.items[1]->kind != VELO_AST_STRING) {
        return;
    }
    velo_fmt_kind_t kind;
    if (arg0.kind == TY_INT) {
        kind = VELO_FMT_INT;
    } else if (arg0.kind == TY_FLOAT) {
        kind = VELO_FMT_FLOAT;
    } else if (arg0.kind == TY_STRING) {
        kind = VELO_FMT_STR;
    } else {
        return;
    }
    const velo_ast_node_t *specn = node->items.items[1];
    char *spec = NULL;
    size_t slen = 0;
    if (!velo_lang_string_unescape(specn->text, specn->text_len, &spec,
                                   &slen)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return;
    }
    char msg[160];
    if (!velo_lang_format_spec_ok(kind, spec, slen, msg, sizeof msg)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s (the spec \"%.*s\" is a literal, so it is checked at "
                "compile time)",
                msg, (int)slen, spec);
    }
    free(spec);
}

/**
 * @brief Does @p t hold an Array at any container depth?
 *
 * The ONE rule behind both refusals: a render would have to agree element for
 * element across two float formatters, so `print` refuses an Array bare or
 * inside a container; `str()` (and so every f-string hole) refuses one inside
 * a container, and bare admits only a rank-1 `Array[U8]`.
 *
 * Readers: type_is_strable; the `print` builtin's argument check in
 * typecheck_call.c.
 */
bool
type_holds_array(type_t t)
{
    if (t.kind == TY_ARRAY) {
        return true;
    }
    if (t.kind == TY_LIST || t.kind == TY_SET || t.kind == TY_DICT ||
        t.kind == TY_TUPLE || t.kind == TY_OPTIONAL) {
        if (t.elem != NULL && type_holds_array(*t.elem)) {
            return true;
        }
        if (t.kind == TY_DICT && t.key != NULL && type_holds_array(*t.key)) {
            return true;
        }
        for (size_t i = 0;
             t.kind == TY_TUPLE && t.elems != NULL && i < t.nelems; i++) {
            if (t.elems[i] != NULL && type_holds_array(*t.elems[i])) {
                return true;
            }
        }
    }
    return false;
}

/**
 * @brief The ONE copy of "str() can render this".
 *
 * The `str()` builtin's argument set: int/float/bool/None/str/char; a struct
 * (it renders through its own `__str__` or the opaque `#<Name>` form, mirroring
 * print) EXCEPT an opaque `@extern` handle, a bare foreign pointer with no
 * string form (rendering it would spell the wrong C type in the native
 * backend); a List / Set / Dict / Tuple (or an optional of one) whose elements
 * print renders, the text print writes; and a rank-1 `Array[U8]`, and ONLY that
 * shape.
 * velo's `str` IS a length-counted, binary-tolerant byte buffer
 * (docs/lang/README.md's byte/codepoint rule), so `str(bytes)` is a COPY of
 * the bytes and nothing else -- no decimal rendering, no separators, no
 * element formatting. That reading is available for U8 and for no other
 * dtype: `str(Array[F32])` would have to MEAN something (a rendering), and the
 * one thing it must not do is quietly reinterpret four float bytes as four
 * characters. A higher rank is excluded for the same reason as at the
 * `@extern` boundary -- a strided or multi-axis block's bytes are not a
 * buffer. (The reverse direction, `Array[U8](s)`, is a CONSTRUCTOR.)
 * A sum renders through the held variant's form (no variant is an `@extern`
 * handle: the sum declaration refuses one).
 * An enum is NOT here: `str(e)` of an enum is rewritten to its `__str__` or
 * its minted name task before this check.
 *
 * Readers (keep in sync by reading THIS, never a copy):
 * - check_native_call's VELO_NAT_ARG_STRABLE arm (the `str()` builtin, and so
 *   every f-string hole, which desugars to it);
 * - typecheck_derive.c synthesize_str_method (`@derive[str]`'s per-field
 *   pre-check), which additionally admits TY_ENUM, whose field renders
 *   through that rewrite -- the one documented difference.
 *
 * The derive copy covers TY_CHAR, so `@derive[str]` accepts a
 * `char` field that `str(c)` renders.
 */
bool
type_is_strable(type_t t)
{
    if (t.kind == TY_OPTIONAL) {
        /* the payload's text, or `None` (DEC-OPT-8) */
        return t.elem != NULL && type_is_strable(*t.elem);
    }
    if (t.kind == TY_LIST || t.kind == TY_SET || t.kind == TY_DICT ||
        t.kind == TY_TUPLE) {
        /* the text `print` writes for it (the same walker); no handle,
         * fallible value or Array inside (str() refuses an Array at any
         * depth, which print does only bare) */
        return !type_renders_handle(t) && !type_renders_errunion(t) &&
               !type_holds_array(t);
    }
    return t.kind == TY_ANY || t.kind == TY_INT || t.kind == TY_FLOAT ||
           t.kind == TY_BOOL || t.kind == TY_NONE || t.kind == TY_STRING ||
           t.kind == TY_CHAR ||
           (t.kind == TY_STRUCT && !(t.sdecl != NULL && t.sdecl->flag)) ||
           t.kind == TY_SUM ||
           (t.kind == TY_ARRAY && t.ndim == 1 && t.dtype == VELO_DTYPE_U8);
}

/**
 * @brief True when rendering a value of type `t` would render an opaque
 * `@extern` handle: `t` IS a handle, or a List / Set / Dict /
 * Tuple holding one at any depth.
 *
 * A bare handle is refused by `print` (no string form); a container of them
 * must be refused for the same reason -- the render walker prints each element,
 * and a handle element is a two-slot cell, not a struct pointer. A struct (or
 * sum) holding a handle FIELD is deliberately not walked: a struct renders
 * through `__str__` or the opaque `#<Name>`, never its fields, so there is no
 * handle to spell. The one reader is `print`'s argument check (the f-string /
 * `str()` path is `type_is_strable`, which asks the same question of a
 * container through this and type_renders_errunion / type_holds_array).
 */
bool
type_renders_handle(type_t t)
{
    if (t.kind == TY_STRUCT) {
        return t.sdecl != NULL && t.sdecl->flag;
    }
    if (t.kind == TY_LIST || t.kind == TY_SET || t.kind == TY_DICT ||
        t.kind == TY_TUPLE) {
        if (t.elem != NULL && type_renders_handle(*t.elem)) {
            return true;
        }
        if (t.kind == TY_DICT && t.key != NULL && type_renders_handle(*t.key)) {
            return true;
        }
        if (t.kind == TY_TUPLE && t.elems != NULL) {
            for (size_t i = 0; i < t.nelems; i++) {
                /* A NULL position is an untyped one (an unbound type
                 * variable on an error path). */
                if (t.elems[i] != NULL && type_renders_handle(*t.elems[i])) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* How deep tc_type_holds_no_handle follows struct fields and sum variants;
 * deeper (or recursive) types answer false. */
#define TC_HANDLE_FREE_DEPTH 8

static bool
holds_no_handle(tc_t *tc, type_t t, int depth)
{
    switch (t.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING:
    case TY_ENUM:
    case TY_CHAR:
    case TY_NONE:
    case TY_BYTES:
        return true;
    case TY_LIST:
    case TY_SET:
    case TY_OPTIONAL:
        return t.elem != NULL && depth < TC_HANDLE_FREE_DEPTH &&
               holds_no_handle(tc, *t.elem, depth + 1);
    case TY_DICT:
        return t.elem != NULL && t.key != NULL &&
               depth < TC_HANDLE_FREE_DEPTH &&
               holds_no_handle(tc, *t.key, depth + 1) &&
               holds_no_handle(tc, *t.elem, depth + 1);
    case TY_STRUCT: {
        const velo_ast_node_t *d = t.sdecl;
        if (d == NULL || d->kind != VELO_AST_STRUCT_DECL ||
            struct_is_extern(d) || velo_ast_decl_is_generic(d) ||
            depth >= TC_HANDLE_FREE_DEPTH) {
            return false;
        }
        for (size_t i = 0; i < d->items.count; i++) {
            const velo_ast_node_t *f = d->items.items[i];
            if (f != NULL && f->kind == VELO_AST_FIELD &&
                !holds_no_handle(tc, tc_field_type(tc, f), depth + 1)) {
                return false;
            }
        }
        return true;
    }
    case TY_SUM: {
        const velo_ast_node_t *d = t.sdecl;
        if (d == NULL || d->kind != VELO_AST_SUM_DECL ||
            velo_ast_decl_is_generic(d) || depth >= TC_HANDLE_FREE_DEPTH) {
            return false;
        }
        /* A variant is a struct, read off the named_decl its check stamped. */
        for (size_t i = 0; i < d->items.count; i++) {
            const velo_ast_node_t *v = d->items.items[i];
            type_t vt = {.kind = TY_STRUCT,
                         .sdecl = v != NULL ? v->named_decl : NULL};
            if (!holds_no_handle(tc, vt, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

/* @ref tc_type_holds_no_handle (typecheck_seam_expr.h). */
bool
tc_type_holds_no_handle(tc_t *tc, type_t t)
{
    return holds_no_handle(tc, t, 0);
}

/**
 * @brief True when rendering a value of type `t` would render a fallible
 * `T ! E` value: `t` IS one, or a List / Set / Dict / Tuple holds one at any
 * depth. A `T ! E` is its result or its error and has no one text, so
 * `str()` (which refuses every container) and `print` (which renders them)
 * refuse it the same way. Read by `print`'s argument check and by the bare
 * statement's silent-drop rule (check_stmt's EXPR_STMT arm), which refuses
 * throwing such a value away unseen.
 */
bool
type_renders_errunion(type_t t)
{
    if (t.kind == TY_ERRUNION) {
        return true;
    }
    if (t.kind == TY_LIST || t.kind == TY_SET || t.kind == TY_DICT ||
        t.kind == TY_TUPLE) {
        if (t.elem != NULL && type_renders_errunion(*t.elem)) {
            return true;
        }
        if (t.kind == TY_DICT && t.key != NULL &&
            type_renders_errunion(*t.key)) {
            return true;
        }
        if (t.kind == TY_TUPLE && t.elems != NULL) {
            for (size_t i = 0; i < t.nelems; i++) {
                /* a NULL position is `any` (an unbound type variable) */
                if (t.elems[i] != NULL && type_renders_errunion(*t.elems[i])) {
                    return true;
                }
            }
        }
    }
    return false;
}

/**
 * @brief True when @p t is a Future whose result is a fallible `T ! E`, or a
 * List / Set / Dict / Tuple holds one at any depth: a spawned fallible
 * task's handle. Its failure is a value on the future, so a handle nobody
 * reads drops it. Read by the bare statement's rule (check_stmt's EXPR_STMT
 * arm) and by check_spawn_handle_read (typecheck_stmt_assign.c).
 */
bool
type_holds_fallible_future(type_t t)
{
    if (t.kind == TY_FUTURE) {
        return t.elem != NULL && type_renders_errunion(*t.elem);
    }
    if (t.kind == TY_LIST || t.kind == TY_SET || t.kind == TY_DICT ||
        t.kind == TY_TUPLE) {
        if (t.elem != NULL && type_holds_fallible_future(*t.elem)) {
            return true;
        }
        if (t.kind == TY_TUPLE && t.elems != NULL) {
            for (size_t i = 0; i < t.nelems; i++) {
                if (t.elems[i] != NULL &&
                    type_holds_fallible_future(*t.elems[i])) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* Check a call to a native builtin against its registry row: arity, each
 * argument's kind, and the declared return type (SAME_NUM = int if every
 * argument is int, else float). */
type_t
check_native_call(tc_t *tc, const velo_ast_node_t *node,
                  const velo_lang_native_t *nf)
{
    size_t argc = node->items.count;
    if (argc < nf->min_argc || argc > nf->max_argc) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s() takes %u..%u argument(s), got %zu", nf->name,
                nf->min_argc, nf->max_argc, argc);
    }
    if (argc == 2 && strcmp(nf->name, "int") == 0) {
        /* int(s, base): always the fallible `int ! ValueError` (no compile-
         * time verdict: the base decides what parses). */
        type_t s = check_expr(tc, node->items.items[0]);
        type_t b = check_expr(tc, node->items.items[1]);
        if (!tc->failed && s.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "int(s, base) takes a str, got %s", tn(s));
        } else if (!tc->failed && b.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "int(s, base) takes an int base, got %s", tn(b));
        }
        if (tc->failed) {
            return scalar(TY_ANY);
        }
        return native_ret_eu(tc, node, TY_INT, "ValueError", "text");
    }
    if (argc == 2 && strcmp(nf->name, "round") == 0) {
        /* round(x, nd): a float to nd decimal digits, a float. */
        type_t x = check_expr(tc, node->items.items[0]);
        type_t d = check_expr(tc, node->items.items[1]);
        if (!tc->failed && x.kind != TY_FLOAT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "round(x, nd) takes a float x, got %s (round(x) of an int "
                    "is the int)",
                    tn(x));
        } else if (!tc->failed && d.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "round(x, nd) takes an int digit count, got %s", tn(d));
        }
        return scalar(TY_FLOAT);
    }
    bool all_int = true;
    bool any_int_like = false;
    bool all_str = argc > 0; /* min/max over strings (DG3a) */
    bool any_str = false;
    bool all_char = argc > 0; /* min/max over chars (DN2) */
    bool any_char = false;
    type_t arg0 = scalar(TY_ANY); /* captured for the conversions' branch */
    for (size_t i = 0; i < argc && !tc->failed; i++) {
        type_t a = check_expr(tc, node->items.items[i]);
        if (i == 0) {
            arg0 = a;
        }
        if (!is_int_like(a.kind)) { /* bool is int-like (0/1) */
            all_int = false;
        } else {
            any_int_like = true;
        }
        if (a.kind == TY_CHAR) {
            any_char = true;
        } else {
            all_char = false;
        }
        if (a.kind == TY_STRING) {
            any_str = true;
        } else {
            all_str = false;
        }
        bool ok;
        switch (nf->arg_kind) {
        case VELO_NAT_ARG_NUMBER:
            ok = is_number(a) ||
                 /* min/max over str (DG3a) and over CHAR (DN2): the checker
                  * already orders both (`"a" < "b"`, `'a' < 'b'`), so the
                  * ordering CONSUMER admits them — the SAME_NUM tail below
                  * enforces ALL-str / ALL-char and types the result. abs is
                  * SAME_NUM+NUMBER too but unary and numeric-only in meaning;
                  * `max_argc > 1` is what keeps it out of both. */
                 (nf->ret_kind == VELO_NAT_RET_SAME_NUM && nf->max_argc > 1 &&
                  (a.kind == TY_STRING || a.kind == TY_CHAR));
            break;
        case VELO_NAT_ARG_INT:
            /* Deliberately NOT is_int_like: bool/char/enum are int-
             * represented, but admitting them here would let a caller pass one
             * to a C function typed for a plain int. */
            ok = a.kind == TY_ANY || a.kind == TY_INT;
            break;
        case VELO_NAT_ARG_BOOL:
            /* The same discipline in the other direction: only a real bool
             * reaches a C function typed _Bool. */
            ok = a.kind == TY_ANY || a.kind == TY_BOOL;
            break;
        case VELO_NAT_ARG_SCALAR:
            /* char too: `int(c)` is the code point (identity, char is int-
             * represented). And `int(e)` of an enum is its member VALUE —
             * the one sanctioned way out of the distinct type; only int()
             * reads an enum (float would just be float(int(e)), spelled). */
            ok = a.kind == TY_ANY || a.kind == TY_INT || a.kind == TY_FLOAT ||
                 a.kind == TY_BOOL || a.kind == TY_STRING ||
                 a.kind == TY_CHAR ||
                 (a.kind == TY_ENUM && strcmp(nf->name, "int") == 0);
            break;
        case VELO_NAT_ARG_STRABLE:
            ok = type_is_strable(a); /* the one copy, see its doc */
            break;
        case VELO_NAT_ARG_STRING:
            ok = a.kind == TY_ANY || a.kind == TY_STRING;
            break;
        case VELO_NAT_ARG_STR_OR_CHAR:
            ok = a.kind == TY_ANY || a.kind == TY_STRING || a.kind == TY_CHAR;
            break;
        case VELO_NAT_ARG_LEN:
            /* bytes too: `len(b)` counts bytes, the same
             * `->len` read as a str's — one representation, one helper. */
            ok = a.kind == TY_ANY || a.kind == TY_LIST || a.kind == TY_STRING ||
                 a.kind == TY_DICT || a.kind == TY_SET || a.kind == TY_CHAN ||
                 a.kind == TY_TUPLE || a.kind == TY_RANGE ||
                 a.kind == TY_ARRAY || a.kind == TY_BYTES;
            break;
        case VELO_NAT_ARG_FILE:
            ok = a.kind == TY_ANY || a.kind == TY_FILE;
            break;
        case VELO_NAT_ARG_CLOSE:
            ok = a.kind == TY_ANY || a.kind == TY_FILE || a.kind == TY_SOCKET;
            break;
        case VELO_NAT_ARG_SOCKET:
            ok = a.kind == TY_ANY || a.kind == TY_SOCKET;
            break;
        case VELO_NAT_ARG_STRUCT:
            /* An opaque `@extern` struct is excluded: its `identity` would be a
             * pointer into foreign memory this runtime neither owns nor keeps
             * alive, so the int it yielded would mean nothing here. */
            ok = a.kind == TY_ANY ||
                 (a.kind == TY_STRUCT && !(a.sdecl != NULL && a.sdecl->flag));
            break;
        case VELO_NAT_ARG_HASHABLE:
            /* hash() of a hashable scalar: int/bool/char/enum/str. NOT FLOAT —
             * its +0.0/-0.0/NaN bit patterns break the hash/eq contract (equal
             * values must hash equal), the same reason Set[float] is rejected.
             * A STRUCT is hashable through its own `__hash__` method
             * (`x.__hash__()`); the plain builtin form is scalars only. */
            ok = a.kind == TY_ANY || a.kind == TY_INT || a.kind == TY_BOOL ||
                 a.kind == TY_CHAR || a.kind == TY_ENUM ||
                 a.kind == TY_STRING || a.kind == TY_BYTES; /* FNV-1a over
                 the bytes: hash(b"abc") == hash("abc") */
            break;
        case VELO_NAT_ARG_FORMAT_SPEC:
            /* format(value, spec): the ONE positional constraint (see the
             * enumerator's doc) — arg 0 is int/float/str, arg 1 is a str. The
             * spec's finer legality (a type char that fits the VALUE's kind)
             * is decided for a LITERAL spec by check_literal_format_spec
             * after this loop (DEC-533-6); only a spec computed at run time
             * is left to the render (formatlang.c). */
            ok = a.kind == TY_ANY ||
                 (i == 0 && (a.kind == TY_INT || a.kind == TY_FLOAT ||
                             a.kind == TY_STRING)) ||
                 (i == 1 && a.kind == TY_STRING);
            break;
        case VELO_NAT_ARG_INT_THEN_STRING:
            ok = a.kind == TY_ANY || a.kind == (i == 0 ? TY_INT : TY_STRING);
            break;
        case VELO_NAT_ARG_FILE_FIRST:
            ok = a.kind == TY_ANY || a.kind == (i == 0 ? TY_FILE : TY_STRING);
            break;
        default: /* VELO_NAT_ARG_ANY */
            ok = true;
            break;
        }
        if (i < 8 && ((nf->int_args >> i) & 1u) != 0) {
            /* an int among the str arguments (s.find(sub, start)) */
            ok = a.kind == TY_ANY || a.kind == TY_INT;
        }
        if (i < 8 && ((nf->char_args >> i) & 1u) != 0 && a.kind == TY_CHAR) {
            ok = true; /* a char fill (s.center(6, '*')) */
        }
        if (!ok) {
            /* `str(b)` of a bytes value gets a hint (use
             * decode(); docs/bytes-design.md §3): a byte string has no text
             * form without a decode step. Only str() — an f-string hole
             * desugars to it — since hash()/min()/ord() are not conversions
             * a decode would make meaningful. */
            char hbuf[160];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s() cannot take %s%s",
                    nf->name, tn(a),
                    a.kind == TY_BYTES && strcmp(nf->name, "str") == 0
                        ? " — use b.decode()"
                    : a.kind == TY_FLOAT && (strcmp(nf->name, "chr") == 0 ||
                                             strcmp(nf->name, "char") == 0)
                        ? " — it takes an int; convert with int(x)"
                        : tc_optional_hint_if(a, node->items.items[i], hbuf,
                                              sizeof hbuf));
        }
    }
    check_literal_format_spec(tc, node, nf, arg0);
    /* `int(<constant float>)` / `round(<constant float>)` that
     * no int64 holds is decidable here (the int("x") discipline)
     * and would fault at every run, so it is a compile error with the
     * runtime's own wording. Only here, where the call is known to be the
     * BUILTIN (a user task may be named `round`); the verdict is the fold's
     * (velo_ast_fold_f2i -> float_ops.h, the helpers both runtimes call). */
    if (!tc->failed && argc == 1 && arg0.kind == TY_FLOAT &&
        (strcmp(nf->name, "int") == 0 || strcmp(nf->name, "round") == 0)) {
        int64_t folded = 0;
        if (velo_ast_fold_f2i(node->items.items[0],
                              strcmp(nf->name, "round") == 0,
                              &folded) == VELO_AST_FOLD_FLOAT_RANGE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s() of a constant: %s",
                    nf->name,
                    velo_lang_fault_text(VELO_LANG_FAULT_FLOAT_TO_INT));
        }
    }
    /* A variadic SAME_NUM native (min/max) requires all arguments to be the
     * SAME numeric type. A mixed int+float has no well-defined result type —
     * the VM returns the ORIGINAL value (min(1, 2.5) is the int 1, so a float
     * typing would be unsound), and the native backend can't represent a
     * sometimes-int- sometimes-float result, so it only ever boxed to the VM.
     * Reject it: both backends agree, and the ambiguity is surfaced rather than
     * silently boxed (write min(float(a), b) to opt into a float compare). abs
     * is SAME_NUM too but unary (argc < 2), so it can never mix. */
    /* min/max over STRINGS (X2 census DG3a): the checker already orders
     * str byte-lexicographically (`"a" < "b"`), so the ordering CONSUMER
     * admits it too — ALL arguments must be str (a str/number mix is the
     * same ambiguity the mixed-numeric rule below rejects), and the call
     * types as str. Ordered STRUCTS (__lt__) stay rejected: the VM's
     * min/max native cannot call back into a user method — DG3b's design
     * step, recorded in the dunder census. (The CHAR half is CLOSED as of
     * DN2; the census row carries why it was not the mechanical change it
     * was filed as.) */
    /* min/max over CHARS (DN2), mirroring the str arm directly above in shape:
     * chars order by code point (the same ordering `<` lowers through), ALL
     * arguments must be char, and the call types as char so the result RENDERS
     * as a character rather than its decimal code point. A char/number or
     * char/str mix is the same ambiguity the str and mixed-numeric rules
     * reject. */
    if (!tc->failed && nf->ret_kind == VELO_NAT_RET_SAME_NUM && any_char) {
        if (!all_char) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() requires all arguments to be the same type — a mix "
                    "of char and other types has no ordering",
                    nf->name);
        }
        return scalar(TY_CHAR);
    }
    if (!tc->failed && nf->ret_kind == VELO_NAT_RET_SAME_NUM && any_str) {
        if (!all_str) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() requires all arguments to be the same type — a mix "
                    "of str and numbers has no ordering",
                    nf->name);
        }
        return scalar(TY_STRING); /* all-str min/max: byte-lexicographic */
    }
    if (!tc->failed && nf->ret_kind == VELO_NAT_RET_SAME_NUM && argc >= 2 &&
        !all_int && any_int_like) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s() requires all arguments to be the same numeric type, not "
                "mixed int and float",
                nf->name);
    }
    /* SAME_NUM's return is now exact for the calls that survive: all-int ->
     * int, all-float -> float (a mixed call rejected just above). */
    if (nf->ret_kind == VELO_NAT_RET_FILE_EU) {
        /* `File ! IoError` (fallible open) */
        return native_ret_eu(tc, node, TY_FILE, "IoError", "path");
    }
    if (nf->ret_kind == VELO_NAT_RET_INT_EU_STR ||
        nf->ret_kind == VELO_NAT_RET_FLOAT_EU_STR) {
        /* Fallible ONLY for a RUNTIME-str overload — int(2.0), int(c),
         * int(e) etc. are infallible conversions and stay plain (wrapping
         * them in `!` would be a type error, deliberately). A string
         * LITERAL argument is COMPILE-TIME decidable: one that parses is
         * a plain scalar (float("inf"), int("42") keep working in const
         * initializers and everywhere else, proven infallible); one that
         * cannot parse is a CHECKER error, not a deferred runtime value.
         * The lexeme is decoded with velo_lang_string_unescape — the ONE
         * decoder both backends' runtimes see (plain, r"…", triple-quoted,
         * escapes, CR normalization) — so the checker's parse
         * verdict is identical to the runtime's BY CONSTRUCTION (a naive
         * quote-strip once mangled r"42" into a false reject). */
        bool is_int = nf->ret_kind == VELO_NAT_RET_INT_EU_STR;
        if (node->items.count == 1 && arg0.kind == TY_STRING) {
            const velo_ast_node_t *a0 = node->items.items[0];
            if (a0->kind == VELO_AST_STRING) {
                char *lit = NULL;
                size_t llen = 0;
                if (!velo_lang_string_unescape(a0->text, a0->text_len, &lit,
                                               &llen)) {
                    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node,
                            "out of memory");
                    return scalar(TY_ANY);
                }
                /* The span core's parse (cgstr.h) -- the very function
                 * both runtimes call, on the decoded (terminated) literal,
                 * so a literal the checker passes is one the runtime parses
                 * and a raw NUL (`int("1\0x")`) is rejected here as it is
                 * there. */
                int64_t iv = 0;
                double fv = 0.0;
                bool bad =
                    is_int
                        ? !velo_cgstr_cstr_parse_i64(lit, (int64_t)llen, &iv)
                        : !velo_cgstr_cstr_parse_f64(lit, (int64_t)llen, &fv);
                if (bad) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "%s(\"%s\") can never parse — the literal is "
                            "checkable at compile time",
                            is_int ? "int" : "float", lit);
                }
                free(lit);
                if (bad) {
                    return scalar(TY_ANY);
                }
                return scalar(is_int ? TY_INT : TY_FLOAT);
            }
            return native_ret_eu(tc, node, is_int ? TY_INT : TY_FLOAT,
                                 "ValueError", "text");
        }
        return scalar(is_int ? TY_INT : TY_FLOAT);
    }
    return native_ret_type(nf, all_int);
}

/* A call: struct construction, a native builtin, or a user task resolved via
 * the signature table. A compound argument may cross a spawn boundary
 * (the VM copy-on-writes it into the child), so there is no
 * boundary-specific argument reject. */
/* Type a call through a function VALUE of type @p ft (TY_FUNC or TY_ANY). A
 * typed function (sig != NULL) checks arity + each argument against the
 * signature and yields its declared return. A sig-less callee (`any`, or a
 * function type over TC_MAX_PARAMS -- both reached only after the check has
 * already failed; the opaque `Func` spelling is reserved)
 * checks the args for their own diagnostics and yields any.
 * Positional-only — a function value carries no parameter names or
 * defaults. */
type_t
check_func_value_call(tc_t *tc, const velo_ast_node_t *node, type_t ft)
{
    tc_comp_note_call(tc, NULL);
    const tc_sig_t *sig = ft.kind == TY_FUNC ? ft.sig : NULL;
    if (sig != NULL) {
        if ((int)node->items.count != sig->nparams) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "function expects %d argument(s), got %zu", sig->nparams,
                    node->items.count);
            return sig->ret;
        }
        for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
            /* Against the parameter's type, as a task call's argument is
             * (an empty `{}`/`[]`/`set()` takes its element types there). */
            type_t arg =
                check_expr_expected(tc, node->items.items[i], sig->params[i]);
            if (!assignable(arg, sig->params[i])) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                        "argument %zu expects %s, got %s", i + 1,
                        tn(sig->params[i]), tn(arg));
            } else {
                mark_widen(node->items.items[i], arg, sig->params[i]);
            }
            /* Door D3f: the function TYPE carries the `mut`
             * position (DEC-802-8 (a)), so a call through a value is D3. */
            if (!tc->failed && i < 32 && ((sig->mut_params >> i) & 1u)) {
                tc_check_mut_arg(tc, node->items.items[i], sig->params[i], NULL,
                                 0, NULL, 0, i + 1);
            }
        }
        /* The value's body (a lambda's) may store a `mut` argument into a
         * capture, which no caller root records. */
        size_t mark = tc_call_alias_begin(tc);
        for (size_t i = 0; i < node->items.count; i++) {
            tc_call_alias_add(tc, node->items.items[i], sig->params[i],
                              i < 32 && ((sig->mut_params >> i) & 1u));
        }
        tc_call_alias_end(tc, mark, true);
        /* DEC-802-4 (b): a local known to hold a lambda or a task reads its
         * summary; any other value may return a capture. */
        const velo_ast_node_t *key = tc_value_borrow_key(tc, node->a);
        tc_callrec_open(tc, node, key, key == NULL, sig->ret, NULL, false,
                        NULL);
        for (size_t i = 0; i < node->items.count; i++) {
            tc_callrec_arg(tc, node, node->items.items[i], (int)i, false,
                           sig->ret, sig->params[i]);
        }
        return sig->ret;
    }
    size_t mark = tc_call_alias_begin(tc);
    for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
        type_t at = check_expr(tc, node->items.items[i]);
        tc_call_alias_add(tc, node->items.items[i], at, true);
    }
    tc_call_alias_end(tc, mark, true);
    return scalar(TY_ANY);
}
