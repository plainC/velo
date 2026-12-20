/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_stmt_assign.c
 * @brief Checker: assignment targets and the unnamed-container rule.
 *
 * The unnamed empty-container binding rule, augmented-assignment operand
 * checks, rebinding, and check_assign_target (with the invariant mutation
 * check point).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/mangle.h" /* the tail-call, unpack and order temps */
#include "velo/lang/native.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPER */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_bulk_internal.h" /* the shared hint */
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h" /* enum_name_value_attr */
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/typecheck_stmt_internal.h"

static const velo_ast_node_t *order_store_value(const tc_t *tc,
                                                const velo_ast_node_t *val);
static bool is_order_let(const velo_ast_node_t *let);

/* A self tail call's argument that does not fit its parameter
 * (typecheck_tailcall.c binds each to a minted temp, @p let): reported as the
 * call would report it, at the argument, by the parameter's own name. */
static void
tail_arg_mismatch(tc_t *tc, const velo_ast_node_t *let, type_t arg,
                  type_t param)
{
    /* The parameter's name is the temp's up to the joint (a user name
     * cannot hold one, lexer.c). */
    int plen = (int)let->text_len;
    for (uint32_t i = 0; i + VELO_MANGLE_JOINT_INTERNAL_LEN <= let->text_len;
         i++) {
        if (memcmp(let->text + i, VELO_MANGLE_JOINT_INTERNAL,
                   VELO_MANGLE_JOINT_INTERNAL_LEN) == 0) {
            plen = (int)i;
            break;
        }
    }
    /* The source name: a rewrite's worker reports as its task. */
    uint32_t tlen = 0;
    const char *tname =
        tc->cur_body != NULL ? decl_name(tc->cur_body, &tlen) : "";
    char hint[256];
    tc_fail(tc, VELO_ERROR_LANG_TYPE, let->b,
            "argument '%.*s' of '%.*s' expects %s, got %s%s", plen, let->text,
            (int)tlen, tname, tn(param), tn(arg),
            protocol_receiver_hint(arg, param, hint, sizeof hint));
}

/* Does @p n contain a CALL anywhere? The purity test the mutation check point
 * needs of an assignment target's BASE.
 *
 * The spliced check re-reads the base to reach the object that was just
 * written. A base with a call in it (`xs[f()].lo = 1`) would call again, and
 * a second call may hand back a DIFFERENT object — so the check would silently
 * test something the program never wrote. Total by construction: it asks
 * whether a call is anywhere in the subtree, not which calls are suspect. */
static velo_ast_visit_t
expr_has_call_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_CALL) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
expr_has_call(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, expr_has_call_visit, NULL);
}

bool
block_is_unpack_desugar(const velo_ast_node_t *blk)
{
    if (blk == NULL || blk->kind != VELO_AST_BLOCK || blk->items.count == 0) {
        return false;
    }
    const velo_ast_node_t *let = blk->items.items[0];
    return let->kind == VELO_AST_LET && let->text != NULL &&
           let->text_len >= VELO_MANGLE_UNPACK_TEMP_LEN &&
           memcmp(let->text, VELO_MANGLE_UNPACK_TEMP,
                  VELO_MANGLE_UNPACK_TEMP_LEN) == 0;
}

bool
unpack_inv_enter(tc_t *tc, const velo_ast_node_t *blk, tc_unpack_inv_t *own,
                 const velo_ast_node_t **outer_blk)
{
    *outer_blk = NULL;
    bool order = blk->kind == VELO_AST_BLOCK && blk->items.count > 0 &&
                 is_order_let(blk->items.items[0]);
    if (!order && !block_is_unpack_desugar(blk)) {
        return false;
    }
    tc_unpack_inv_t *ui = tc->unpack_inv;
    if (ui != NULL) {
        /* A nested target list's block is an item of its parent's, and so
         * is a target's value-first block (tc_order_value_first). */
        for (size_t i = 0; i < ui->blk->items.count; i++) {
            if (ui->blk->items.items[i] == blk) {
                *outer_blk = ui->blk;
                ui->blk = blk;
                return false;
            }
        }
    }
    if (order) {
        return false;
    }
    own->blk = blk;
    own->outer = ui;
    own->n = 0;
    tc->unpack_inv = own;
    return true;
}

/* Do @p a and @p b spell the same call-free owner path (`r`, `o.r`,
 * `xs[0]`)? Anything else counts as different: a second re-test of one
 * owner is redundant, never wrong. */
static bool
inv_base_same(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_STRING:
        return a->text_len == b->text_len &&
               memcmp(a->text, b->text, a->text_len) == 0;
    case VELO_AST_ATTR:
        return a->text_len == b->text_len &&
               memcmp(a->text, b->text, a->text_len) == 0 &&
               inv_base_same(a->a, b->a);
    case VELO_AST_INDEX:
        return inv_base_same(a->a, b->a) && inv_base_same(a->b, b->b);
    default:
        return false;
    }
}

void
unpack_inv_record(tc_t *tc, const velo_ast_node_t *sd,
                  const velo_ast_node_t *base, const velo_ast_node_t *store)
{
    tc_unpack_inv_t *ui = tc->unpack_inv;
    for (size_t i = 0; i < ui->n; i++) {
        if (ui->at[i].sd == sd && inv_base_same(ui->at[i].base, base)) {
            return;
        }
    }
    if (ui->n == TC_UNPACK_INV_MAX) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, store,
                "a destructuring or chained assignment may store into "
                "fields of at most %d values whose struct has an invariant",
                TC_UNPACK_INV_MAX);
        return;
    }
    ui->at[ui->n].sd = sd;
    ui->at[ui->n].base = base;
    ui->at[ui->n].store = store;
    ui->n++;
}

/* What a store may change that an owner path reads: a name it rebinds, a
 * field of that name, or any element. */
typedef struct {
    velo_ast_kind_t kind; /* IDENT, ATTR or INDEX */
    const char *text;
    uint32_t len;
} inv_touch_t;

static velo_ast_visit_t
base_reads_visit(const velo_ast_node_t *n, void *ctx)
{
    const inv_touch_t *t = ctx;
    if (n->kind == t->kind &&
        (n->kind == VELO_AST_INDEX ||
         (n->text_len == t->len && memcmp(n->text, t->text, t->len) == 0))) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* May the stores of desugar block @p blk change which value the owner path
 * @p base names, so a re-test after the last store would read another value
 * than the one written? A store rebinding a name the path reads, storing a
 * field of that name, or storing an element when it indexes does. */
static bool
unpack_stores_move_base(const velo_ast_node_t *blk, const velo_ast_node_t *base)
{
    for (size_t i = 0; i < blk->items.count; i++) {
        const velo_ast_node_t *st = blk->items.items[i];
        if (st->kind == VELO_AST_BLOCK) {
            if (unpack_stores_move_base(st, base)) {
                return true;
            }
            continue;
        }
        const velo_ast_node_t *t = st->kind == VELO_AST_ASSIGN ? st->a : NULL;
        if (t == NULL) {
            continue;
        }
        inv_touch_t touch = {t->kind, t->text, t->text_len};
        if ((t->kind == VELO_AST_IDENT || t->kind == VELO_AST_ATTR ||
             t->kind == VELO_AST_INDEX) &&
            velo_ast_visit(base, base_reads_visit, &touch)) {
            return true;
        }
    }
    return false;
}

/* Is @p st one of @p ui's recorded field stores? */
static bool
is_recorded_store(const tc_unpack_inv_t *ui, const velo_ast_node_t *st)
{
    for (size_t i = 0; i < ui->n; i++) {
        if (ui->at[i].store == st) {
            return true;
        }
    }
    return false;
}

/* Does a call (a dunder the checker rewrote a store or read into included)
 * run in @p blk after its first field store into an invariant struct
 * (*@p after: one has run)? It would run user code while that invariant is
 * not yet re-tested. The temporary's binding and read-ahead reads come
 * before any store. */
static bool
unpack_call_after_store(const velo_ast_node_t *blk, const tc_unpack_inv_t *ui,
                        bool *after)
{
    for (size_t i = 0; i < blk->items.count; i++) {
        const velo_ast_node_t *st = blk->items.items[i];
        if (st->kind == VELO_AST_IF) { /* the star's length check */
            continue;
        }
        if (st->kind == VELO_AST_BLOCK) {
            if (unpack_call_after_store(st, ui, after)) {
                return true;
            }
            continue;
        }
        if (*after && expr_has_call(st)) {
            return true;
        }
        *after = *after || is_recorded_store(ui, st);
    }
    return false;
}

void
unpack_inv_leave(tc_t *tc, velo_ast_node_t *blk, tc_unpack_inv_t *ui)
{
    tc->unpack_inv = ui->outer;
    if (tc->failed || ui->n == 0) {
        return;
    }
    bool after = false;
    if (unpack_call_after_store(blk, ui, &after)) {
        const velo_ast_node_t *sd = ui->at[0].sd;
        tc_fail(tc, VELO_ERROR_LANG_TYPE, ui->at[0].store,
                "cannot store into a field of '%.*s' here: a later part of "
                "this assignment calls code (a dunder included) before its "
                "invariant is re-tested after the last store; store it in a "
                "statement of its own or move the field store last",
                (int)sd->text_len, sd->text);
        return;
    }
    for (size_t i = 0; i < ui->n; i++) {
        if (unpack_stores_move_base(blk, ui->at[i].base)) {
            const velo_ast_node_t *sd = ui->at[i].sd;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, ui->at[i].store,
                    "cannot store into a field of '%.*s' here: another "
                    "store of this assignment may change which value the "
                    "field belongs to before its invariant is re-tested "
                    "after the last store; store it in a statement of its "
                    "own",
                    (int)sd->text_len, sd->text);
            return;
        }
    }
    /* NOT under `quiet` (the provisional pass never mutates), and once: the
     * same tree is checked again (the VM oracle, then codegen; a mono
     * clone), and an earlier check left its re-tests last. */
    if (tc->quiet ||
        stmt_is_invariant_check(blk->items.items[blk->items.count - 1])) {
        return;
    }
    for (size_t i = 0; i < ui->n; i++) {
        if (!append_invariant_check(tc, blk, blk, ui->at[i].sd,
                                    ui->at[i].base)) {
            return;
        }
    }
}

/* Is @p n a spliced invariant mutation check?
 *
 * THE IDEMPOTENCY TEST, and it reads the SHAPE rather than a mark on purpose:
 * a mark would have to survive velo_ast_clone (monomorphization copies whole
 * bodies), and the shape survives everything because it is what was built. The
 * check is unforgeable for the same reason its callee is — the name carries
 * the internal joint, which no identifier in any source file can. */
bool
stmt_is_invariant_check(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_IF || n->b == NULL ||
        n->b->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *st = n->b->items.items[0];
    if (st == NULL || st->kind != VELO_AST_EXPR_STMT || st->a == NULL ||
        st->a->kind != VELO_AST_CALL) {
        return false;
    }
    const velo_ast_node_t *callee = st->a->a;
    static const char fault[] = VELO_LANG_NATIVE_INVARIANT_FAULT;
    return callee != NULL && callee->kind == VELO_AST_IDENT &&
           callee->text_len == sizeof(fault) - 1 &&
           memcmp(callee->text, fault, sizeof(fault) - 1) == 0;
}

/* True if @p n is an EMPTY container literal (`[]`, `{}`, `()`, an empty set):
 * a literal with no elements, hence no inferable element type. Binding it to a
 * NEW local without a type annotation is a type error — the static language
 * requires the element type be named (`x: List[int] = []`), just as a bare
 * `list` annotation is rejected. */
bool
is_empty_container_literal(const velo_ast_node_t *n)
{
    return n != NULL && n->items.count == 0 &&
           (n->kind == VELO_AST_LIST || n->kind == VELO_AST_DICT ||
            n->kind == VELO_AST_SET || n->kind == VELO_AST_TUPLE);
}

/* THE ONE TEST for "an unshadowed zero-argument `set()` call".
 * Such a call synthesises Set[<none>]: the element type is unnamed until an
 * expected type, an annotation or a later use supplies it. THREE sites read
 * it, and they must agree on what counts (a different notion of "unshadowed"
 * in any one is a silent divergence between an annotation that works and a
 * binding that does not):
 *   - check_expr_expected's `set()` arm (typecheck_expr.c): the call takes the
 *     expected Set[T]'s element type;
 *   - check_call_builtin's `set` arm (typecheck_call.c): the call is typed
 *     Set[<none>];
 *   - is_unnamed_empty_container (below): a NEW unannotated
 *     binding of it is refused.
 * "Unshadowed" = no user task named `set`, or the callee is a macro-pinned
 * builtin (velo_ast_callee_is_pinned_builtin, which skips the lookup exactly
 * as check_call does). */
static bool
is_unshadowed_set_call(tc_t *tc, const velo_ast_node_t *n, size_t nargs)
{
    if (n == NULL || n->kind != VELO_AST_CALL || n->items.count != nargs ||
        n->a == NULL || n->a->kind != VELO_AST_IDENT || n->a->text_len != 3 ||
        memcmp(n->a->text, "set", 3) != 0) {
        return false;
    }
    return velo_ast_callee_is_pinned_builtin(n->a) ||
           sig_lookup(tc, n->a->text, n->a->text_len) == NULL;
}

/* The zero-argument form, read by the sites listed above. */
bool
is_bare_set_call(tc_t *tc, const velo_ast_node_t *n)
{
    return is_unshadowed_set_call(tc, n, 0);
}

/* @ref is_set_from_list_call (typecheck_internal.h): unshadowed exactly as
 * is_bare_set_call. */
bool
is_set_from_list_call(tc_t *tc, const velo_ast_node_t *n)
{
    return is_unshadowed_set_call(tc, n, 1);
}

/* @ref is_bare_chan_call (typecheck_internal.h): the `Chan` arm of
 * check_call_special_forms types the construction `Chan[<none>]`, so
 * check_expr_expected names its element from an expected `Chan[T]` (the
 * twin of the `set()` arm). Unshadowed exactly as is_bare_set_call. */
bool
is_bare_chan_call(tc_t *tc, const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_CALL || n->a == NULL ||
        n->a->kind != VELO_AST_IDENT || n->a->text_len != 4 ||
        memcmp(n->a->text, "Chan", 4) != 0) {
        return false;
    }
    return velo_ast_callee_is_pinned_builtin(n->a) ||
           sig_lookup(tc, n->a->text, n->a->text_len) == NULL;
}

/* The bare `set()` constructor is the empty set literal's twin:
 * an unshadowed zero-arg call named `set` (is_bare_set_call) synthesises
 * Set[<none>], and binding it to a NEW unannotated local leaves the element
 * type unnamed.
 * Read by check_assign_target's two new-binding sites, which therefore ask
 * this instead of is_empty_container_literal alone. */
static bool
is_unnamed_empty_container(tc_t *tc, const velo_ast_node_t *n)
{
    return is_empty_container_literal(n) || is_bare_set_call(tc, n);
}

/* @ref is_unnamed_container_value (typecheck_internal.h). */
bool
is_unnamed_container_value(tc_t *tc, const velo_ast_node_t *n)
{
    return is_unnamed_empty_container(tc, n) || is_bare_chan_call(tc, n);
}

/* Refuse iterating an UNCONSTRAINED empty literal (DEC-753-1
 * (b)): `for v in []`, `[x for x in {}]`, `{k: 1 for k in set()}`. The
 * literal's element type is the bottom element, so the loop variable would
 * have no type to bind -- the same refusal, in the same wording family, as
 * binding `xs = []` (fail_unnamed_container_binding). The empty tuple is not
 * read (its element list is empty by construction). Returns true after
 * raising the error. Read by iter_elem_via_dunder, the one choke point for a
 * `for` and a comprehension. */
bool
fail_unnamed_empty_iterable(tc_t *tc, const velo_ast_node_t *iterable)
{
    if (iterable == NULL || tc->failed || iterable->kind == VELO_AST_TUPLE ||
        !is_unnamed_empty_container(tc, iterable)) {
        return false;
    }
    const char *word = iterable->kind == VELO_AST_DICT   ? "dict"
                       : iterable->kind == VELO_AST_LIST ? "list"
                                                         : "set";
    const char *spell =
        iterable->kind == VELO_AST_DICT
            ? "Dict[str, int] = {}"
            : (iterable->kind == VELO_AST_LIST ? "List[int] = []"
                                               : "Set[int] = set()");
    tc_fail(tc, VELO_ERROR_LANG_TYPE, iterable,
            "an empty %s needs a type annotation: it has no element to bind "
            "the loop variable to (name the type first, e.g. `xs: %s`, then "
            "iterate `xs`)",
            word, spell);
    return true;
}

/* Which kind of container, somewhere inside @p t, has no element type: TY_LIST
 * / TY_SET / TY_CHAN (no element), TY_DICT (no key or no value), or TY_ANY when
 * @p t names every element. The shape test above sees only a literal
 * `[]` / `{}` / `set()` written directly at a binding; this reads the TYPE, so
 * `xs = [set()]`, `t = (set(), 1)` and an inferred `return {}` are caught by
 * the same rule as `x = set()`: nothing downstream can name the element, and
 * a struct add into it would fault at run time.
 *
 * Reads only the recorded type, so it is answerable only after the
 * return-inference fixpoint settles (tc->types != NULL, the recording pass):
 * a forward reference is TY_ANY mid-fixpoint, which elem_ptr stores as NULL.
 * The empty tuple is deliberately not read (its element list is NULL by
 * construction, not by omission). Depth-bounded: the element types are pooled,
 * so a cycle is impossible, but the walk is not worth an unbounded recursion.
 */
static ty_kind_t
unnamed_kind_walk(type_t t, int depth)
{
    if (depth > 8) {
        return TY_ANY;
    }
    switch (t.kind) {
    case TY_LIST:
    case TY_SET:
    case TY_CHAN:
        return t.elem == NULL ? t.kind : unnamed_kind_walk(*t.elem, depth + 1);
    case TY_DICT:
        if (t.key == NULL || t.elem == NULL) {
            return TY_DICT;
        }
        {
            ty_kind_t k = unnamed_kind_walk(*t.key, depth + 1);
            return k != TY_ANY ? k : unnamed_kind_walk(*t.elem, depth + 1);
        }
    case TY_TUPLE:
        for (uint32_t i = 0; t.elems != NULL && i < t.nelems; i++) {
            ty_kind_t k = t.elems[i] != NULL
                              ? unnamed_kind_walk(*t.elems[i], depth + 1)
                              : TY_ANY;
            if (k != TY_ANY) {
                return k;
            }
        }
        return TY_ANY;
    default:
        return TY_ANY;
    }
}

ty_kind_t
unnamed_container_kind(type_t t)
{
    return unnamed_kind_walk(t, 0);
}

/* The diagnostic for an unannotated NEW binding whose value has an unnamed
 * container: the hint names the container KIND, so a set is told
 * `Set[int] = set()` and not the list spelling. @p nested is from
 * unnamed_container_kind, or TY_ANY for a literal written directly (read off
 * the node @p rhs). A container nested in the value (`[set()]`) is told to
 * name the WHOLE type. */
static void
fail_unnamed_container_binding(tc_t *tc, const velo_ast_node_t *stmt,
                               const velo_ast_node_t *rhs, ty_kind_t nested,
                               const char *name, int name_len)
{
    if (nested == TY_CHAN && is_bare_chan_call(tc, rhs)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "a channel needs a concrete element type — annotate it (e.g. "
                "`%.*s: Chan[int] = Chan(...)`)",
                name_len, name);
        return;
    }
    if (nested == TY_CHAN) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "a channel inside this value has no element type - annotate "
                "`%.*s` with the whole type so the channel's element type is "
                "named",
                name_len, name);
        return;
    }
    if (nested != TY_ANY) {
        const char *word = nested == TY_SET    ? "set"
                           : nested == TY_DICT ? "dict"
                                               : "list";
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "an empty %s inside this value has no element type - annotate "
                "`%.*s` with the whole type so the %s's element type is named",
                word, name_len, name, word);
        return;
    }
    const char *word = "container";
    const char *spell = "List[int] = []";
    if (rhs != NULL && rhs->kind == VELO_AST_DICT) {
        word = "dict";
        spell = "Dict[str, int] = {}";
    } else if (rhs != NULL &&
               (rhs->kind == VELO_AST_SET || rhs->kind == VELO_AST_CALL)) {
        word = "set";
        spell = "Set[int] = set()";
    } else if (rhs != NULL && rhs->kind == VELO_AST_LIST) {
        word = "list";
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
            "an empty %s needs a type annotation (e.g. `%.*s: %s`)", word,
            name_len, name, spell);
}

/* Does `slot op= rhs` compute a value its SLOT cannot hold (over every
 * augmented operator)? @p binop is the binary operator the
 * augmented one applies (velo_token_augassign_binop). The value has the type
 * `slot binop rhs` has -- float for `/`, else float when either
 * side is a float and int otherwise (a bool operand widens)
 * -- and the store writes it back into the slot, whose type never changes: an
 * int or bool slot cannot take a float, a bool slot cannot take the int
 * result. An INFERRED local's slot does change (its store
 * re-types it, exactly as the plain `x = x op v` does), so check_assign_target
 * rewrites that case to the plain form and only an annotated local, a field
 * and an element reach the refusal. Such a store is
 * refused with the message the equivalent plain store `slot = slot op rhs`
 * gets (each arm of check_assign_target spells its own), which @p sum names.
 * Before this, `mut x: int; x += 0.5` was accepted: the VM's Debug kind walk
 * aborted on the float stored into an int slot and native truncated. A float
 * slot holds any numeric result; a generic (TY_VAR / TY_ANY) side is decided
 * per clone. A REFINED numeric slot narrows every sum: the result is a plain
 * base number the refinement was never checked against, exactly the plain
 * store's refusal. */
static bool
aug_sum_narrows(velo_token_kind_t binop, type_t slot, type_t rhs, type_t *sum)
{
    if (slot.refine != NULL && (slot.kind == TY_INT || slot.kind == TY_FLOAT)) {
        /* A refined slot is only ever written through its checked
         * constructor; the augmented result is a plain base number. */
        bool f = slot.kind == TY_FLOAT || binop == VELO_TOK_SLASH ||
                 rhs.kind == TY_FLOAT;
        *sum = scalar(f ? TY_FLOAT : TY_INT);
        return true;
    }
    if (slot.kind != TY_INT && slot.kind != TY_BOOL) {
        return false;
    }
    if (rhs.kind != TY_FLOAT && rhs.kind != TY_INT && rhs.kind != TY_BOOL) {
        return false;
    }
    bool is_float = binop == VELO_TOK_SLASH || rhs.kind == TY_FLOAT;
    if (is_float) {
        *sum = scalar(TY_FLOAT);
        return true;
    }
    if (slot.kind == TY_BOOL) {
        /* `b &= c` / `|=` / `^=` of two bools is a bool and fits. */
        if (rhs.kind == TY_BOOL && velo_token_is_bool_bitop(binop)) {
            return false;
        }
        *sum = scalar(TY_INT);
        return true;
    }
    return false;
}

/* THE STR SUGAR: `s += t` on a str NAME is `s = s + t`, an append, IDENT
 * targets only as for a dunder (a field or element keeps the numeric rule).
 * Under `quiet` the tree stays as it is. @p ty is the target's type. */
static void
aug_str_sugar(tc_t *tc, const velo_ast_node_t *stmt, type_t ty)
{
    if (tc->quiet) {
        return;
    }
    velo_ast_node_t *mut_stmt = (velo_ast_node_t *)stmt;
    velo_ast_node_t *recv = velo_ast_clone(stmt->a);
    velo_ast_node_t *sum = derive_named(VELO_AST_BINARY, stmt, NULL, 0);
    if (recv == NULL || sum == NULL) {
        velo_ast_free(recv);
        free(sum);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    sum->op = VELO_TOK_PLUS;
    sum->a = recv;
    sum->b = mut_stmt->b;
    mut_stmt->b = sum;
    mut_stmt->op = VELO_TOK_ASSIGN;
    velo_ast_stamp_str_append(mut_stmt);
    (void)check_expr(tc, recv);
    record_node_type(tc, sum, ty);
}

/* `s *= n` on a str local, or `f |= g` on a `@flags` enum local: the rewrite
 * `x = x op v` (@p binop), the same IDENT-only sugar as aug_str_sugar without
 * its append stamp. */
static void
aug_plain_sugar(tc_t *tc, const velo_ast_node_t *stmt, velo_token_kind_t binop,
                type_t ty)
{
    if (tc->quiet) {
        return;
    }
    velo_ast_node_t *mut_stmt = (velo_ast_node_t *)stmt;
    velo_ast_node_t *recv = velo_ast_clone(stmt->a);
    velo_ast_node_t *prod = derive_named(VELO_AST_BINARY, stmt, NULL, 0);
    if (recv == NULL || prod == NULL) {
        velo_ast_free(recv);
        free(prod);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    prod->op = binop;
    prod->a = recv;
    prod->b = mut_stmt->b;
    mut_stmt->b = prod;
    mut_stmt->op = VELO_TOK_ASSIGN;
    (void)check_expr(tc, recv);
    record_node_type(tc, prod, ty);
}

/* Are @p slot and @p rhs fit operands of the augmented @p op?
 * Numbers, like the plain operator's own arm; `%=` and the bitwise `|= &= ^=
 * <<= >>=` take integers only (a float `%` or `|` is refused, and `x %= 2.0`
 * is `x = x % 2.0`). Reports the failure itself, the message the plain
 * operator uses. */
static bool
aug_operands_ok(tc_t *tc, const velo_ast_node_t *stmt, type_t slot, type_t rhs)
{
    if (!is_number(slot) || !is_number(rhs)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "augmented assignment requires numbers");
        return false;
    }
    velo_token_kind_t binop = velo_token_augassign_binop(stmt->op);
    bool int_only = binop == VELO_TOK_PIPE || binop == VELO_TOK_AMP ||
                    binop == VELO_TOK_CARET || binop == VELO_TOK_SHL ||
                    binop == VELO_TOK_SHR;
    if (int_only && (!is_int_like(slot.kind) || !is_int_like(rhs.kind))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "'%s' requires integer operands, got %s and %s",
                "bitwise operator", tn(slot), tn(rhs));
        return false;
    }
    return true;
}

/* A rebind that carries no value facts (@p ty unread by a WRITE). Out of
 * line, like assign_rebind, to keep the record off check_assign_target's
 * frame. */
static void
rebind_plain(sym_t *cur, tc_rebind_how_t how, type_t ty)
{
    tc_rebind_t r = {.how = how, .ty = ty};
    flow_rebind(&cur->flow, &r);
    cur->capture = TC_CAPTURE_NONE;
}

/* Rebinds @p cur to the value @p rhs_e of type @p ty (@p how: FIXED keeps
 * the annotated type; @p val is the value's own type), its ownership,
 * frozen and presence facts with it. Out of line:
 * the rebind and frozen records would otherwise sit twice in
 * check_assign_target's frame. */
static void
assign_rebind(tc_t *tc, sym_t *cur, const velo_ast_node_t *rhs_e,
              const velo_ast_node_t *target, tc_rebind_how_t how, type_t ty,
              type_t val)
{
    tc_frozen_t fz = tc_bind_frozen(tc, rhs_e, ty, cur->flow.mutable, target);
    tc_rebind_t r = {.how = how,
                     .ty = how == TC_REBIND_FIXED ? (type_t){0} : ty,
                     .owns = handle_expr_owns(tc, rhs_e),
                     .present = tc_value_present(val)};
    tc_rebind_frozen(&r, fz);
    flow_rebind(&cur->flow, &r);
    cur->capture = TC_CAPTURE_NONE;
}

/* check_spawn_handle_read's query and walk: does the subtree READ the name?
 * A plain `h = ...` rebinding is a write, not a read. */
typedef struct {
    const char *name;
    uint32_t len;
} handle_read_q_t;

static velo_ast_visit_t
handle_read_visit(const velo_ast_node_t *n, void *ctx)
{
    const handle_read_q_t *q = ctx;
    if (n->kind == VELO_AST_IDENT && n->text_len == q->len &&
        memcmp(n->text, q->name, q->len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
        n->a != NULL && n->a->kind == VELO_AST_IDENT) {
        /* Walk the value only: the target is written, not read. */
        return n->b != NULL &&
                       velo_ast_visit(n->b, handle_read_visit, (void *)q)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* A fallible task's handle must be read (the bare form is refused in
 * check_stmt's EXPR_STMT arm): `h = spawn f()` whose name `h` no read in the
 * enclosing task mentions drops f's `fail` unseen, on both backends. This
 * records the binding once its type is known; tc_check_spawn_handles asks
 * after the whole program is folded, so a read an `@` fold removes does not
 * count. ANY read of the name counts (not path sensitive). `_ = spawn f()` is
 * the discard. */
void
check_spawn_handle_read(tc_t *tc, const velo_ast_node_t *stmt)
{
    if (tc->failed || tc->quiet || stmt->b == NULL ||
        stmt->b->kind != VELO_AST_SPAWN || tc->cur_body == NULL) {
        return;
    }
    const velo_ast_node_t *id = stmt->kind == VELO_AST_LET ? stmt : stmt->a;
    if (id == NULL ||
        (stmt->kind != VELO_AST_LET &&
         (stmt->op != VELO_TOK_ASSIGN || id->kind != VELO_AST_IDENT))) {
        return;
    }
    const sym_t *s = sym_find(tc, id->text, id->text_len);
    if (s == NULL || !type_holds_fallible_future(s->flow.ty)) {
        return;
    }
    for (size_t i = 0; i < tc->n_spawn_handles; i++) {
        if (tc->spawn_handles[i].stmt == stmt) {
            return; /* a loop's re-check pass: already recorded */
        }
    }
    if (tc->n_spawn_handles == tc->spawn_handles_cap) {
        size_t cap = tc->spawn_handles_cap ? tc->spawn_handles_cap * 2 : 8;
        tc_spawn_handle_t *g = realloc(tc->spawn_handles, cap * sizeof *g);
        if (g == NULL) {
            return; /* out of memory: no refusal rather than a wrong one */
        }
        tc->spawn_handles = g;
        tc->spawn_handles_cap = cap;
    }
    tc->spawn_handles[tc->n_spawn_handles++] =
        (tc_spawn_handle_t){tc->cur_body, stmt, s->flow.ty, tc->cur_mod};
}

/* Refuse each recorded handle no read of its name in its body mentions. */
void
tc_check_spawn_handles(tc_t *tc)
{
    if (tc->types == NULL) {
        return; /* an effect probe: the real check reports */
    }
    for (size_t i = 0; i < tc->n_spawn_handles && !tc->failed; i++) {
        const tc_spawn_handle_t *h = &tc->spawn_handles[i];
        const velo_ast_node_t *id =
            h->stmt->kind == VELO_AST_LET ? h->stmt : h->stmt->a;
        handle_read_q_t q = {id->text, id->text_len};
        if (velo_ast_visit(h->decl, handle_read_visit, &q)) {
            continue;
        }
        uint16_t saved_mod = tc->cur_mod;
        tc->cur_mod = h->mod; /* the diagnostic names the body's own file */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, h->stmt,
                "the handle '%.*s' of a fallible task (%s) is never read, so "
                "any failure in the task is thrown away; `await` or `select` "
                "it, or write `_ = spawn ...` to discard it",
                (int)id->text_len, id->text,
                tn(h->ty.kind == TY_FUTURE ? *h->ty.elem : h->ty));
        tc->cur_mod = saved_mod;
    }
}

/* A literal node @p text (an INT) or a bool (@p text NULL, @p flag) built at
 * @p at for the slice helpers' flag and bound arguments. */
static velo_ast_node_t *
slice_lit(const velo_ast_node_t *at, const char *text, bool flag)
{
    velo_ast_node_t *n = text != NULL
                             ? derive_named(VELO_AST_INT, at, text, 1)
                             : derive_named(VELO_AST_BOOL, at, NULL, 0);
    if (n != NULL && text == NULL) {
        n->flag = flag;
    }
    return n;
}

/* Type the bounds and the step of the SLICE @p target (each an integer; a
 * literal zero step is refused here, a computed one faults) into @p bty
 * (lo, hi, step; unset where absent). */
static bool
slice_bounds_ok(tc_t *tc, const velo_ast_node_t *stmt,
                const velo_ast_node_t *target, type_t bty[3])
{
    const velo_ast_node_t *bounds[3] = {
        target->b, target->c,
        target->items.count > 0 ? target->items.items[0] : NULL};
    for (size_t i = 0; i < 3; i++) {
        if (bounds[i] == NULL) {
            continue;
        }
        bty[i] = check_expr(tc, bounds[i]);
        if (tc->failed) {
            return false;
        }
        if (bty[i].kind != TY_INT && bty[i].kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "a slice %s must be an integer, got %s",
                    i == 2 ? "step" : "bound", tn(bty[i]));
            return false;
        }
    }
    int64_t sv = 0;
    if (bounds[2] != NULL && const_int_index(bounds[2], &sv) && sv == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt, "a slice step may not be zero");
        return false;
    }
    return true;
}

/* Rewrite @p stmt (an ASSIGN with the SLICE target, or a DEL of one) into the
 * expression statement `<helper>(xs, has_lo, lo, has_hi, hi, has_step, step
 * [, val])`, the operands in source order: an absent bound or step is a False
 * flag beside a 0. @p xs / @p bty / @p val / @p vt are what the checker
 * already typed; the call takes them armed. */
static void
slice_rewrite(tc_t *tc, velo_ast_node_t *stmt, type_t xs, const type_t bty[3],
              velo_ast_node_t *val, type_t vt, const char *alias,
              const char *own)
{
    velo_ast_node_t *target = stmt->a;
    velo_ast_node_t *bounds[3] = {
        target->b, target->c,
        target->items.count > 0 ? target->items.items[0] : NULL};
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
    velo_ast_node_t *callee =
        derive_named(VELO_AST_IDENT, stmt, own, (uint32_t)strlen(own));
    velo_ast_node_t *ops[8] = {target->a};
    size_t nops = 1;
    bool ok = call != NULL && callee != NULL;
    for (size_t i = 0; i < 3 && ok; i++) {
        velo_ast_node_t *flag = slice_lit(stmt, NULL, bounds[i] != NULL);
        velo_ast_node_t *num =
            bounds[i] != NULL ? bounds[i] : slice_lit(stmt, "0", false);
        ops[nops++] = flag;
        ops[nops++] = num;
        ok = flag != NULL && num != NULL;
    }
    if (ok && val != NULL) {
        ops[nops++] = val;
    }
    for (size_t i = 0; i < nops && ok; i++) {
        ok = ast_items_append(&call->items, ops[i]);
    }
    if (!ok) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    call->a = callee;
    velo_ast_node_t *xs_n = target->a;
    /* The SLICE shell is left childless and freed; the call owns its parts. */
    target->a = NULL;
    target->b = NULL;
    target->c = NULL;
    target->items.count = 0;
    stmt->a = call;
    stmt->b = NULL;
    stmt->op = VELO_TOK_EOF;
    velo_ast_free(target);
    stmt->kind = VELO_AST_EXPR_STMT;
    size_t narmed = tc->narmed; /* this site is outside check_call's core */
    tc_arm_checked_arg(tc, xs_n, xs);
    if (val != NULL) {
        tc_arm_checked_arg(tc, val, vt);
    }
    for (size_t i = 0; i < 3; i++) {
        if (bounds[i] != NULL) {
            tc_arm_checked_arg(tc, bounds[i], bty[i]);
        }
    }
    type_t rt = call_prelude_helper(tc, call, alias, own);
    tc->narmed = narmed;
    record_node_type(tc, call, rt);
}

/* `xs[lo:hi:step] = ys` (plain `=` only): the statement becomes the call of
 * the prelude's `_set_slice`, so both backends lower it with no new
 * construct. ys is a List of xs's own element type, nothing else (as
 * `extend`). */
static void
check_slice_assign(tc_t *tc, velo_ast_node_t *stmt)
{
    velo_ast_node_t *target = stmt->a;
    reject_const_mutation(tc, target->a, stmt); /* pre-fold */
    if (tc->failed) {
        return;
    }
    type_t xs = check_expr(tc, target->a);
    if (tc->failed) {
        return;
    }
    if (tc_kind_is_shared(xs.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot assign to a slice of %s: a shared List takes whole-"
                "element writes only",
                tn(xs));
        return;
    }
    if (xs.kind != TY_LIST) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "slice assignment requires a List, got %s%s", tn(xs),
                xs.kind == TY_STRING ? " (a str is immutable)" : "");
        return;
    }
    type_t bty[3];
    if (!slice_bounds_ok(tc, stmt, target, bty)) {
        return;
    }
    type_t rhs = check_expr_expected(tc, stmt->b, xs);
    if (tc->failed) {
        return;
    }
    if (rhs.kind != TY_LIST || !assignable(rhs, xs) || !assignable(xs, rhs)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot assign %s to a slice of %s (a slice takes a List of "
                "the same element type)",
                tn(rhs), tn(xs));
        return;
    }
    check_mutation_root(tc, target->a, stmt); /* the list needs a mut root */
    /* D7, as `extend`: each element of ys is stored (@c vt is the element). */
    tc_check_store_frozen(tc, target->a, order_store_value(tc, stmt->b),
                          deref_or_any(rhs.elem), &rhs, stmt);
    if (tc->failed || tc->quiet) {
        return; /* the provisional pass must not mutate the tree */
    }
    slice_rewrite(tc, stmt, xs, bty, stmt->b, rhs,
                  VELO_PRELUDE_HELPER(set_slice), "_set_slice");
}

/* ---- The value-first store (docs/lang/execution-order.md, G15) ---- */

/* Is evaluating @p n unordered against anything a store's other side does:
 * no code runs, nothing faults, and nothing is read that a call could
 * change? A name (a callee cannot rebind one: there are no mutable globals),
 * a literal, a negated number, a List or tuple literal of such, an empty
 * Dict or Set. */
static bool
order_free(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return true;
    }
    switch (n->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
        return true;
    case VELO_AST_UNARY:
        return n->op == VELO_TOK_MINUS && n->a != NULL &&
               (n->a->kind == VELO_AST_INT || n->a->kind == VELO_AST_FLOAT);
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
        for (size_t i = 0; i < n->items.count; i++) {
            if (!order_free(n->items.items[i])) {
                return false;
            }
        }
        return true;
    case VELO_AST_DICT:
    case VELO_AST_SET:
        return n->items.count == 0;
    default:
        return false;
    }
}

/* Does the field, element or slice target @p t evaluate a part (its base,
 * index, bounds or step) that is not order_free? */
static bool
target_orders(const velo_ast_node_t *t)
{
    if (t->kind != VELO_AST_ATTR && t->kind != VELO_AST_INDEX &&
        t->kind != VELO_AST_SLICE) {
        return false;
    }
    if (!order_free(t->a)) {
        return true;
    }
    if (t->kind == VELO_AST_ATTR) {
        return false;
    }
    if (!order_free(t->b) || !order_free(t->c)) {
        return true;
    }
    for (size_t i = 0; i < t->items.count; i++) {
        if (!order_free(t->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* The type target @p t stores, probed under `quiet` (no diagnostics, no
 * rewrite; the store's own check types it for real): a field's type, an
 * element's, a slice's List. TY_ANY when the probe cannot say (a
 * `__setitem__`, an error the real check reports). */
static type_t
order_value_type(tc_t *tc, const velo_ast_node_t *t)
{
    bool was_quiet = tc->quiet;
    tc->quiet = true;
    type_t r = scalar(TY_ANY);
    if (t->kind == VELO_AST_ATTR) {
        r = check_expr(tc, t);
    } else {
        type_t xs = check_expr(tc, t->a);
        if (t->kind == VELO_AST_SLICE) {
            r = xs.kind == TY_LIST ? xs : scalar(TY_ANY);
        } else if (xs.kind == TY_LIST || xs.kind == TY_DICT ||
                   xs.kind == TY_SHARED_LIST || xs.kind == TY_SHARED_DICT) {
            r = deref_or_any(xs.elem);
        } else if (xs.kind == TY_ARRAY) {
            r = array_elem_type(xs);
        }
    }
    tc->quiet = was_quiet;
    return r;
}

/* Is @p let the binding tc_order_value_first made? */
static bool
is_order_let(const velo_ast_node_t *let)
{
    return let->kind == VELO_AST_LET && let->text != NULL &&
           let->text_len >= VELO_MANGLE_ORDER_TEMP_LEN &&
           memcmp(let->text, VELO_MANGLE_ORDER_TEMP,
                  VELO_MANGLE_ORDER_TEMP_LEN) == 0;
}

/* The value a store's frozen doors judge: the expression its value-first
 * temporary @p val holds, or @p val itself. The temporary is the program's
 * own value moved, not a second owner, so the doors see what was written. */
static const velo_ast_node_t *
order_store_value(const tc_t *tc, const velo_ast_node_t *val)
{
    const velo_ast_node_t *let = tc->order_let;
    if (let != NULL && val != NULL && val->kind == VELO_AST_IDENT &&
        val->text_len == let->text_len &&
        memcmp(val->text, let->text, let->text_len) == 0) {
        return let->b;
    }
    return val;
}

/* @ref tc_order_value_first (typecheck_stmt_internal.h). The temporary is
 * typed by the target (`xs[f()] = []` keeps its element type), immutable
 * and never read again; a value its type does not fit binds at its own
 * type, so the store reports the mismatch as a store. Not under `quiet`:
 * the provisional pass never mutates the tree. A re-check of the rewritten
 * tree finds a name in the value and leaves it. */
bool
tc_order_value_first(tc_t *tc, velo_ast_node_t *stmt)
{
    if (tc->quiet || tc->failed || stmt->kind != VELO_AST_ASSIGN ||
        stmt->op != VELO_TOK_ASSIGN || stmt->a == NULL || stmt->b == NULL ||
        !target_orders(stmt->a) || order_free(stmt->b)) {
        return false;
    }
    type_t vt = order_value_type(tc, stmt->a);
    velo_ast_node_t *ann =
        vt.kind != TY_ANY
            ? type_to_annotation(tc, vt, stmt->b->line, stmt->b->col)
            : NULL;
    char nm[48];
    int len =
        snprintf(nm, sizeof nm, VELO_MANGLE_ORDER_TEMP "%u", tc->order_seq++);
    const char *name =
        velo_ast_own_text((velo_ast_node_t *)tc->program, nm, (size_t)len);
    /* At the store's position: a faulting value is reported at the store,
     * as an unrewritten one is. */
    velo_ast_node_t *let =
        name != NULL ? derive_named(VELO_AST_LET, stmt, name, (uint32_t)len)
                     : NULL;
    velo_ast_node_t *ref =
        name != NULL ? derive_named(VELO_AST_IDENT, stmt, name, (uint32_t)len)
                     : NULL;
    velo_ast_node_t *asg = malloc(sizeof *asg);
    velo_ast_list_t items = {0};
    if (let == NULL || ref == NULL || asg == NULL ||
        !ast_items_append(&items, let) || !ast_items_append(&items, asg)) {
        free((void *)items.items);
        free(asg);
        velo_ast_free(ref);
        velo_ast_free(let);
        velo_ast_free(ann);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return false;
    }
    *asg = *stmt; /* the store, whole: position, comments, target */
    let->a = ann;
    let->b = asg->b;
    asg->b = ref;
    velo_ast_node_t blk = {0};
    blk.kind = VELO_AST_BLOCK;
    blk.line = stmt->line;
    blk.col = stmt->col;
    blk.aux = -1;
    blk.mod_id = stmt->mod_id;
    blk.tmpl_line = stmt->tmpl_line;
    blk.tmpl_col = stmt->tmpl_col;
    blk.expanded_from = stmt->expanded_from;
    blk.items = items;
    *stmt = blk;
    return true;
}

/* Bind an assignment/declaration target to @p rhs, honouring an annotation.
 * NOTE the branch-merge poison gate is deliberately READ-side only (the IDENT
 * arm of check_expr): a plain `x = e` here may validate against a poisoned
 * name's stale type without erroring, but it does not un-poison (only a fresh
 * sym_define does), so every subsequent READ still errors — no
 * deref-through-wrong-type escapes. Do not assume a compound `x += e` guards
 * poison itself; its RHS read of x is what errors. */
void
check_assign_target(tc_t *tc, const velo_ast_node_t *stmt)
{
    if (stmt->kind == VELO_AST_LET) {
        /* An annotated `x: T = e` fixes T; an unannotated `mut x = e` infers
         * x's type from the init (like a plain `x = e`, re-typable). */
        bool annotated = stmt->a != NULL;
        type_t declared =
            annotated ? ty_from_annotation(tc, stmt->a) : scalar(TY_ANY);
        type_t conc = scalar(TY_ANY);  /* what a protocol/sum-typed
                                          local is bound to, when known */
        type_t init = scalar(TY_NONE); /* the initializer's own type */
        if (stmt->b != NULL) {
            /* An annotated function type flows into a lambda initialiser so its
             * params infer (`add: (int) -> int = lambda x: x + 1`). */
            type_t rhs = annotated ? check_expr_expected(tc, stmt->b, declared)
                                   : check_expr(tc, stmt->b);
            init = rhs;
            if (!tc->failed && is_order_let(stmt) &&
                (!annotated || !assignable(rhs, declared))) {
                /* Its own type: the store reports a mismatch as a store. */
                declared = rhs;
                annotated = false;
            }
            if (!tc->failed && stmt->flag) {
                (void)reject_parallel_outer_alias(tc, stmt->b, rhs, stmt);
            }
            if (!annotated) {
                declared = rhs; /* infer */
                /* `mut x = []` (a LET without annotation) from an empty literal
                 * infers an untyped container — name the element type instead.
                 */
                if (!tc->failed && is_unnamed_empty_container(tc, stmt->b)) {
                    fail_unnamed_container_binding(tc, stmt, stmt->b, TY_ANY,
                                                   stmt->text,
                                                   (int)stmt->text_len);
                } else if (!tc->failed && tc->types != NULL) {
                    ty_kind_t k = unnamed_container_kind(rhs);
                    if (k != TY_ANY) {
                        fail_unnamed_container_binding(tc, stmt, stmt->b, k,
                                                       stmt->text,
                                                       (int)stmt->text_len);
                    }
                }
            } else if (!tc->failed && !assignable(rhs, declared)) {
                char hint[256];
                if (stmt->tail_arg) {
                    tail_arg_mismatch(tc, stmt, rhs, declared);
                } else {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                            "cannot assign %s to '%.*s' of type %s%s", tn(rhs),
                            (int)stmt->text_len, stmt->text, tn(declared),
                            protocol_receiver_hint(rhs, declared, hint,
                                                   sizeof hint));
                }
            } else {
                mark_widen(stmt->b, rhs, declared);
                conc = rhs;
            }
        }
        /* the frozen facts the new value brings, asked
         * BEFORE the define resets the name's own (`mut x: T = x.f`), with
         * the binding's birth mutability (a re-declared name keeps it). */
        const sym_t *prev = sym_find(tc, stmt->text, stmt->text_len);
        if (prev != NULL && tc_lend_use_blocked(tc, prev, stmt)) {
            return;
        }
        bool order = is_order_let(stmt);
        tc_frozen_t fz =
            order
                ? (tc_frozen_t){.frozen = false}
                : tc_bind_frozen(tc, stmt->b, declared,
                                 prev != NULL ? prev->flow.mutable : stmt->flag,
                                 stmt);
        if (order) {
            tc->order_let = stmt;
        }
        sym_define_at(tc, stmt, stmt->text, stmt->text_len, declared, annotated,
                      stmt->flag);
        sym_set_frozen(tc, stmt->text, stmt->text_len, fz);
        if (annotated && stmt->b != NULL && conc.kind == TY_STRUCT &&
            (declared.kind == TY_PROTOCOL || declared.kind == TY_SUM)) {
            sym_set_concrete(tc, stmt->text, stmt->text_len, conc);
        }
        sym_set_owns_handle(tc, stmt->text, stmt->text_len,
                            handle_expr_owns(tc, stmt->b));
        if (declared.kind == TY_OPTIONAL) {
            sym_set_present(tc, stmt->text, stmt->text_len,
                            tc_value_present(init));
        }
        if (stmt->b == NULL) {
            /* A DECLARATION WITHOUT AN INITIALIZER is not an assignment
             * (docs/lang/README.md "Local bindings must be
             * definitely assigned"): the name is unassigned until a
             * binding on every path. Before this, `mut f: (int) -> int`
             * then `f(1)` read the VM's zero slot as a function and
             * SEGFAULTED (a struct or a List the same), while native read
             * an uninitialized C local. The ordinary definite-assignment
             * machinery then decides every read, path-sensitively. A
             * RE-declaration of a live name RESETS it: the VM's value-less LET
             * stores None into the slot, so the old value is gone (second
             * review: keeping the state let a re-declared function / List read
             * None and SEGFAULT, an int read 0). */
            sym_t *s = sym_find(tc, stmt->text, stmt->text_len);
            if (s != NULL) {
                s->flow.maybe_unassigned = true;
                s->flow.declared_unset = true;
            }
        }
        return;
    }
    /* ASSIGN: a=target, b=value, op = '=' / '+=' / '-='. */
    const velo_ast_node_t *target = stmt->a;
    /* Struct field assignment `p.field [op]= v`: resolve the field (this also
     * annotates the ATTR with its index) and check against the field's type. */
    if (target->kind == VELO_AST_ATTR) {
        reject_const_mutation(tc, target, stmt); /* pre-fold */
        /* An `@extern` view field is a READ-ONLY window onto C-owned memory
         * — refuse the write before resolving further (the C side owns the
         * pointee; velo never writes through a view). The base is checked
         * QUIETLY: the un-quiet check below re-checks it for real, so an
         * ordinary base's diagnostics are not emitted twice. */
        bool vq = tc->quiet;
        tc->quiet = true;
        type_t vbase = check_expr(tc, target->a);
        tc->quiet = vq;
        if (!tc->failed && vbase.kind == TY_STRUCT && vbase.sdecl != NULL &&
            vbase.sdecl->flag &&
            field_index(vbase.sdecl, target->text, target->text_len) >= 0) {
            /* The field-exists test keeps the refusal honest: a body-less
             * handle, or a MISSPELLED view field, still gets the "has no
             * field" diagnostic below — a message asserting a read-only
             * field exists when none does would be a false claim (review). */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign to '%.*s': an '@extern' view field is "
                    "read-only (the C side owns the struct)",
                    (int)target->text_len, target->text);
            return;
        }
        if (!tc->failed && vbase.kind == TY_STRUCT && vbase.sdecl != NULL &&
            field_index(vbase.sdecl, target->text, target->text_len) < 0 &&
            method_is_property(
                method_lookup(vbase.sdecl, target->text, target->text_len))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign to '%.*s': a '@property' is read-only",
                    (int)target->text_len, target->text);
            return;
        }
        if (!tc->failed && vbase.kind == TY_ENUM && vbase.sdecl != NULL &&
            enum_name_value_attr(vbase.sdecl, target)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign to '.%.*s': an enum value's name and value "
                    "are read-only",
                    (int)target->text_len, target->text);
            return;
        }
        /* THE MUTATION CHECK POINT (replacing the earlier
         * fence). A write to a field of an invariant-carrying struct is
         * followed by a re-test of that struct's predicate; check_block does
         * the splicing, this decides whether there is one to splice.
         *
         * KEYED ON THE ASSIGNED FIELD'S OWNING STRUCT — the type of the
         * target's BASE — not on the shape of the expression that names it,
         * which is what makes it total: `r.lo`, `b.inner.lo` and `xs[0].lo`
         * are three syntaxes for one thing, a write to a field of a value of
         * this type, and any rule enumerating the syntaxes would be missing
         * whichever one is added next. Every op is covered for the same
         * reason: `+=` and `-=` are writes.
         *
         * ONLY THE INNERMOST OWNER NEEDS IT. `b.r.lo = 1` cannot break `b`'s
         * own invariant, because a predicate may not read a by-REFERENCE field
         * (slice 4b-1's whitelist) and a struct field is one — so `b`'s
         * predicate cannot mention anything reachable through `r`. That is a
         * consequence of the soundness rule, not an assumption on top of it.
         *
         * Recorded rather than acted on here, because a statement can only be
         * spliced in by the block that holds it — and the call fence below
         * cannot be asked yet (see it). */
        if (!tc->failed && vbase.kind == TY_STRUCT &&
            struct_invariant(vbase.sdecl) != NULL) {
            tc->pending_inv_sdecl = vbase.sdecl;
            tc->pending_inv_base = target->a;
        }
        type_t ft = check_expr(tc, target); /* field type + annotates aux */
        /* A CALL IN THE BASE IS REFUSED. The spliced check re-reads the base
         * to reach the object that was written; with a call in it (`xs[f()]`)
         * the re-read is a SECOND call, which may hand back a different object
         * — silently checking something the program never wrote, and running
         * the callee's side effects twice. `t: S = xs[f()]` then `t.lo = …` is
         * the fix.
         *
         * ASKED AFTER check_expr, NOT BEFORE, and the difference is a whole
         * defect class. check_expr REWRITES a dunder base IN PLACE — `bx[0]`
         * becomes `bx.__getitem__(0)`, `(h + g)` becomes `h.__add__(g)` — so
         * before it there is no CALL to see. MEASURED with the test above the
         * rewrite: the FIRST check accepted `bx[0].a = 9` on a Box whose
         * `__getitem__` returns an invariant-carrying struct, spliced a check
         * that re-invoked the user's `__getitem__`, and the program was
         * refused only by the BACKEND's re-check — which reports with no file
         * path (`velo: 16:10: error: …`), the surfacing this gate exists to
         * prevent. Keyed on the pending record because `vbase` was resolved
         * before the rewrite. */
        if (tc->pending_inv_sdecl != NULL && expr_has_call(target->a)) {
            const velo_ast_node_t *sd0 = tc->pending_inv_sdecl;
            tc->pending_inv_sdecl = NULL;
            tc->pending_inv_base = NULL;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign to a field of '%.*s' through a call: the "
                    "invariant is re-tested after the write, and calling again "
                    "could reach a different value — bind it to a name first",
                    (int)sd0->text_len, sd0->text);
            return;
        }
        /* The field's type is the RHS's expected type — so an empty `[]`/`{}`
         * literal takes its element type from the field (and `{}` under a
         * Set[T] field disambiguates to a set), exactly as a plain
         * reassignment flows the symbol's type. A non-literal RHS is checked
         * identically to before. */
        type_t rhs = check_expr_expected(tc, stmt->b, ft);
        if (tc->failed) {
            return;
        }
        check_mutation_root(tc, target, stmt); /* field-set needs a mut root */
        tc_check_store_frozen(tc, target->a, order_store_value(tc, stmt->b),
                              rhs, NULL, stmt); /* D7 */
        type_t sum;
        if (velo_token_is_augassign(stmt->op)) {
            if (!aug_operands_ok(tc, stmt, ft, rhs)) {
                return;
            }
            if (aug_sum_narrows(velo_token_augassign_binop(stmt->op), ft, rhs,
                                &sum)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "cannot assign %s to a field of type %s", tn(sum),
                        tn(ft));
            }
        } else if (!assignable(rhs, ft)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign %s to a field of type %s", tn(rhs), tn(ft));
        } else {
            mark_widen(stmt->b, rhs, ft);
        }
        return;
    }
    /* List/dict element assignment `xs[i] [op]= v` (mutates in place). */
    if (target->kind == VELO_AST_INDEX) {
        reject_const_mutation(tc, target, stmt); /* pre-fold */
        type_t xs = check_expr(tc, target->a);
        /* The SECOND evaluating arm, and it must ask BEFORE anything below
         * reads `target->b`: every non-array arm reads that node alone, so an
         * unrefused `xs[0, junk] = 5` would assign through `xs[0]` and never
         * check the rest. Asked after the BASE is typed since T4, because the
         * refusal is type-directed — see reject_multi_arg_bracket. */
        if (reject_multi_arg_bracket(tc, target, xs)) {
            return;
        }
        if (tc_kind_is_shared(xs.kind)) {
            tc_shared_assign(tc, stmt, xs); /* a handle: no `mut` root */
            return;
        }
        if (xs.kind == TY_SERVED_DICT) {
            /* a handle: no `mut` root */
            tc_served_assign(tc, (velo_ast_node_t *)stmt, xs);
            return;
        }
        /* A struct defining `__setitem__` backs index ASSIGNMENT (DN3):
         * `obj[i] = v` -> `obj.__setitem__(i, v)`, the write half of the
         * `__getitem__` pair. Three things are load-bearing here:
         *
         * BEFORE the index and RHS are checked, mirroring the __getitem__
         * rewrite — the method's own parameter types are the contract, and
         * check_call re-checks both sub-expressions once. Checking them here
         * first would type them against a container this target is not.
         *
         * PLAIN `=` ONLY. `obj[i] += v` would have to compose __getitem__ and
         * __setitem__, which is a separate decision; it falls through to the
         * refusal below, whose message now names the dunder.
         *
         * mut RECEIVER, enforced by running check_mutation_root BEFORE the
         * rewrite: a method may mutate through `self`, so this is a mutation
         * of `obj` and the immutability rule must fire on a non-mut binding
         * exactly as it does for a list. After the rewrite the statement is an
         * ordinary method call and nothing would ask again. */
        if (!tc->failed && stmt->op == VELO_TOK_ASSIGN &&
            xs.kind == TY_STRUCT && xs.sdecl != NULL &&
            method_lookup(xs.sdecl, "__setitem__", 11) != NULL) {
            if (tc->quiet) {
                /* The provisional pass must not mutate the tree, and cannot
                 * validate either (tc_fail is a no-op under quiet — the
                 * reports-inside-a-green-ladder shape DG1's review proved
                 * dead by planting a never-assignable type). */
                return;
            }
            check_mutation_root(tc, target, stmt);
            if (tc->failed) {
                return;
            }
            velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
            if (call == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
                return;
            }
            velo_ast_node_t *mut_stmt = (velo_ast_node_t *)stmt;
            velo_ast_node_t *tgt = mut_stmt->a; /* the INDEX node */
            velo_ast_node_t *recv = tgt->a;
            velo_ast_node_t *idx = tgt->b;
            velo_ast_node_t *val = mut_stmt->b;
            tgt->a = NULL;
            tgt->b = NULL;
            mut_stmt->a = NULL;
            mut_stmt->b = NULL;
            velo_ast_free(tgt); /* the INDEX shell, now childless */
            velo_ast_node_t *sargs[2] = {idx, val};
            type_t set_rt = build_dunder_call(tc, call, recv, sargs, 2,
                                              "__setitem__", 11, NULL, NULL);
            /* A store has no result to propagate, match or discard, so a
             * fallible __setitem__ would drop its failure unseen. */
            if (!tc->failed && type_renders_errunion(set_rt)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "this element store calls a __setitem__ that can fail "
                        "(%s), and a store cannot handle the failure; call "
                        "the method with `!`, `match` or `_ = ...` instead",
                        tn(set_rt));
            }
            /* The statement is not an assignment: it is the CALL, in
             * expression-statement position. */
            mut_stmt->kind = VELO_AST_EXPR_STMT;
            mut_stmt->op = 0;
            mut_stmt->a = call;
            return;
        }
        type_t iv = check_expr(tc, target->b);
        /* The container's element/value type is the RHS's expected type (see
         * the ATTR arm above) — TY_ANY when the target isn't a known container
         * (rejected just below). */
        type_t exp_val = (xs.kind == TY_DICT || xs.kind == TY_LIST)
                             ? deref_or_any(xs.elem)
                         : xs.kind == TY_ARRAY ? array_elem_type(xs)
                                               : scalar(TY_ANY);
        type_t rhs = check_expr_expected(tc, stmt->b, exp_val);
        if (tc->failed) {
            return;
        }
        if (xs.kind == TY_TUPLE || xs.kind == TY_RANGE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "a %s is immutable; its elements cannot be assigned",
                    xs.kind == TY_TUPLE ? "tuple" : "range");
            return;
        }
        check_mutation_root(tc, target, stmt); /* elem-set needs a mut root */
        tc_check_store_frozen(tc, target->a, order_store_value(tc, stmt->b),
                              rhs, NULL, stmt); /* D7 */
        if (xs.kind == TY_DICT) {
            /* d[k] = v inserts or updates; the key + value must be compatible.
             */
            if (xs.key != NULL && !assignable(iv, deref_or_any(xs.key))) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "dict key expects %s, got %s", tn(deref_or_any(xs.key)),
                        tn(iv));
                return;
            }
            if (!velo_token_is_augassign(stmt->op)) {
                tc_check_key_insert(tc, target->b, deref_or_any(xs.key), 0,
                                    false, stmt);
            }
            type_t val = deref_or_any(xs.elem);
            /* Record the ELEMENT type on the INDEX target. Unlike an ATTR
             * target (checked via check_expr, which records it) an INDEX
             * assignment target is not checked as an expression, so it has no
             * rtype — but a backend needs it to type the stored value (e.g.
             * `d[k] += v` selects a typed ADD_INT off the target's kind). */
            record_node_type(tc, target, val);
            type_t sum;
            if (velo_token_is_augassign(stmt->op)) {
                if (!aug_operands_ok(tc, stmt, val, rhs)) {
                    return;
                }
                if (aug_sum_narrows(velo_token_augassign_binop(stmt->op), val,
                                    rhs, &sum)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                            "cannot assign %s to a dict of %s values", tn(sum),
                            tn(val));
                }
            } else if (!assignable(rhs, val)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "cannot assign %s to a dict of %s values", tn(rhs),
                        tn(val));
            } else {
                mark_widen(stmt->b, rhs, val); /* int -> dict[_,float] slot */
            }
            return;
        }
        if (xs.kind == TY_ARRAY) {
            /* `a[i] = v` / `t[i, j] = v` NARROWS into the storage format
             * (dtype.h's contract: integer stores WRAP, float stores round to
             * nearest-even). The accepted RHS is the WIDENED element type —
             * the same array_elem_type the read yields — so the two directions
             * cannot disagree about the class. */
            for (size_t k = 0; k < index_arity(target); k++) {
                type_t ik = k == 0 ? iv : check_expr(tc, index_arg(target, k));
                if (!is_int_like(ik.kind)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                            "an index must be an integer, got %s", tn(ik));
                    return;
                }
            }
            /* NULL for @p is_view: an assignment TARGET keeps T4's equality
             * rule, so `t[i] = row` on a rank-2 tensor is still the rank
             * error rather than a whole-row store (admitting the
             * partial index as a READ only — `t[i][j] = v` reaches its
             * element through the view the base expression yields). */
            if (!tensor_static_index_ok(tc, xs, stmt, target, NULL)) {
                return;
            }
            type_t aelem = array_elem_type(xs);
            record_node_type(tc, target, aelem);
            type_t sum;
            if (velo_token_is_augassign(stmt->op)) {
                if (!aug_operands_ok(tc, stmt, aelem, rhs)) {
                    return;
                }
                if (aug_sum_narrows(velo_token_augassign_binop(stmt->op), aelem,
                                    rhs, &sum)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                            "cannot store %s into %s (its elements widen to "
                            "%s)",
                            tn(sum), tn(xs), tn(aelem));
                }
            } else if (!assignable(rhs, aelem)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "cannot store %s into %s (its elements widen to %s)",
                        tn(rhs), tn(xs), tn(aelem));
            } else {
                mark_widen(stmt->b, rhs, aelem); /* int -> an F32 array */
            }
            return;
        }
        if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
            char hbuf[80];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "index assignment requires a list or dict, got %s%s",
                    tn(xs),
                    setitem_dunder_hint(xs, stmt->op, hbuf, sizeof hbuf));
            return;
        }
        if (!is_int_like(iv.kind)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "a list index must be an integer, got %s", tn(iv));
            return;
        }
        type_t elem =
            xs.kind == TY_LIST ? deref_or_any(xs.elem) : scalar(TY_ANY);
        /* Record the ELEMENT type on the INDEX target (see the dict case). */
        record_node_type(tc, target, elem);
        type_t sum;
        if (velo_token_is_augassign(stmt->op)) {
            if (!aug_operands_ok(tc, stmt, elem, rhs)) {
                return;
            }
            if (aug_sum_narrows(velo_token_augassign_binop(stmt->op), elem, rhs,
                                &sum)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "cannot assign %s to a list of %s", tn(sum), tn(elem));
            }
        } else if (!assignable(rhs, elem)) { /* store may widen int->float */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign %s to a list of %s", tn(rhs), tn(elem));
        } else {
            mark_widen(stmt->b, rhs, elem); /* int -> list[float] slot */
        }
        return;
    }
    if (target->kind == VELO_AST_SLICE) {
        check_slice_assign(tc, (velo_ast_node_t *)stmt);
        return;
    }
    if (target->kind != VELO_AST_IDENT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "only simple names can be assigned");
        return;
    }
    sym_t *cur = sym_find(tc, target->text, target->text_len);
    if (cur != NULL && tc_lend_use_blocked(tc, cur, target)) {
        return;
    }
    /* a plain scalar `x = e` / `x += e` reassigning an OUTER
     * binding inside a parallel for writes shared state — reject it (the
     * augmented and plain forms both land here; check_mutation_root covers the
     * field/element/append forms). A fresh binding (cur == NULL) is a new
     * loop-local and is fine. */
    if (cur != NULL && reject_parallel_outer_write(tc, cur, stmt, target->text,
                                                   target->text_len)) {
        return;
    }
    /* THE INFERRED-LOCAL AUGMENTED SUM: `mut x = 1; x += 0.5`
     * means `x = x + 0.5` -- the unannotated local is re-typed by its store
     * exactly as the plain form does, so the sum that does not fit the
     * old slot REBINDS the name instead of being refused.
     * ONE copy of the rule: the statement is rewritten to the plain
     * `x = x + v` and takes the plain path below (rebind + binding stamp), so
     * neither backend sees an augmented store to a retyped name. The RHS type
     * is probed under `quiet` (no diagnostics, no tree mutation, so checking it
     * twice is safe; the pre-pass already re-checks every body) because the
     * rewrite must happen BEFORE the one real check of the RHS; an annotated
     * local and every field / element target keep the refusal (their
     * plain forms are refused). Under an outer `quiet` the tree is not
     * mutated (the dunder sugar's contract): the rebind alone is applied. */
    if (cur != NULL && !cur->flow.annotated &&
        velo_token_is_augassign(stmt->op) &&
        (cur->flow.ty.kind == TY_INT || cur->flow.ty.kind == TY_BOOL)) {
        bool was_quiet = tc->quiet;
        tc->quiet = true;
        type_t probe = check_expr(tc, stmt->b);
        tc->quiet = was_quiet;
        /* RE-FIND: the probe may sym_define (a comprehension binder, a lambda
         * parameter) and grow tc->syms, dangling `cur`. */
        cur = sym_find(tc, target->text, target->text_len);
        type_t sum;
        if (!tc->failed && aug_sum_narrows(velo_token_augassign_binop(stmt->op),
                                           cur->flow.ty, probe, &sum)) {
            if (was_quiet) {
                rebind_plain(cur, TC_REBIND_INFERRED, sum);
                return;
            }
            velo_ast_node_t *mut_stmt = (velo_ast_node_t *)stmt;
            velo_ast_node_t *recv = velo_ast_clone(target);
            if (recv == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
                return;
            }
            /* derive_binary takes both operands (frees them on its OOM). */
            velo_ast_node_t *bin = derive_binary(
                stmt, velo_token_augassign_binop(stmt->op), recv, mut_stmt->b);
            mut_stmt->b = bin;
            if (bin == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
                return;
            }
            mut_stmt->op = VELO_TOK_ASSIGN;
        }
    }
    /* Reassigning an already-typed local flows its type into the RHS as the
     * expected type, so a lambda RHS infers its params from the local's
     * function type (`f: (int) -> int = …; f = lambda x: x + 1`) — mirroring
     * the LET annotated branch. A new binding (cur == NULL) has no expectation.
     */
    type_t rhs = cur != NULL ? check_expr_expected(tc, stmt->b, cur->flow.ty)
                             : check_expr(tc, stmt->b);
    if (tc->failed) {
        return;
    }
    if (cur != NULL) {
        /* RE-FIND: checking the RHS may sym_define (a comprehension's
         * binder, a lambda's params), and a define that grows tc->syms
         * reallocs it, so the pointer taken above may dangle (a
         * heap-use-after-free a task with ~16 comprehensions hit).
         * The entry itself survives at its index. */
        cur = sym_find(tc, target->text, target->text_len);
    }
    if (cur != NULL) {
        /* ANY write to the name (`=`, or a `+=` dunder that may hand back a
         * different implementor) forgets the concrete type its declaration
         * bound it to (sym_t.flow.has_conc). */
        rebind_plain(cur, TC_REBIND_WRITE, (type_t){0});
        tc_conc_kill(tc, target->text, target->text_len);
        /* Record the target local's type on the LHS ident. An assign target is
         * not otherwise checked as an expression, so it has no rtype — but a
         * backend needs it (a sum/any local reassigned from a variant struct
         * needs the {tag, obj} wrap at codegen). This is the DECLARED type;
         * an inferred local's plain `=` re-stamps it with the type it is
         * rebound at, below (the stamp is the binding's type
         * AFTER the store, which is what both backends bind by). */
        record_node_type(tc, target, cur->flow.ty);
    }
    if (velo_token_is_augassign(stmt->op)) {
        velo_token_kind_t aug_binop = velo_token_augassign_binop(stmt->op);
        if (cur == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, target,
                    "augmented assignment to unbound name '%.*s'",
                    (int)target->text_len, target->text);
            return;
        }
        /* `n += 1` READS n first: the same three read guards an IDENT read
         * asks (a declared-but-unassigned `mut n: int`, and
         * an assigned-on-some-paths name, both slipped past here). */
        if (sym_read_blocked(tc, cur, target)) {
            return;
        }
        /* THE DUNDER SUGAR (X2 census DG1): `a += b` on a struct that
         * defines `__add__` desugars to `a = a.__add__(b)` — the exact
         * dispatch `a = a + b` already gets, which is what made the old
         * numbers-only refusal here the census's "purest case" (the
         * compiler could, only the sugar refused). IDENT targets only in
         * this slice: a field/element target (`o.f += b`, `xs[i] += b`)
         * keeps the numeric rule — a receiver clone there re-evaluates
         * the base path, and though mutation roots are name-rooted (so a
         * re-read is pure today), that argument deserves its own slice.
         * Under `quiet` the tree is not mutated (the try_arith_dunder
         * contract): the dunder's declared return validates instead. */
        if (cur->flow.ty.kind == TY_STRUCT && cur->flow.ty.sdecl != NULL &&
            dunder_of_binop(aug_binop) != NULL) {
            const char *dunder = dunder_of_binop(aug_binop);
            uint32_t dlen = (uint32_t)strlen(dunder);
            const velo_ast_node_t *m =
                method_lookup(cur->flow.ty.sdecl, dunder, dlen);
            if (m != NULL) {
                if (tc->quiet) {
                    /* The provisional pass must not mutate the tree — and
                     * it cannot VALIDATE here either: tc_fail is a no-op
                     * under quiet, so any "check" in this arm is the
                     * reports-inside-a-green-ladder shape (the review
                     * PROVED the first cut's quiet validation dead by
                     * planting a never-assignable type — nothing failed).
                     * The real pass does all the checking. */
                    return;
                }
                type_t ret;
                {
                    velo_ast_node_t *recv = velo_ast_clone(target);
                    velo_ast_node_t *call =
                        derive_named(VELO_AST_CALL, stmt, NULL, 0);
                    if (recv == NULL || call == NULL) {
                        velo_ast_free(recv);
                        free(call);
                        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt,
                                "out of memory");
                        return;
                    }
                    velo_ast_node_t *mut_stmt = (velo_ast_node_t *)stmt;
                    velo_ast_node_t *arg = mut_stmt->b;
                    mut_stmt->b = NULL;
                    velo_ast_node_t *aargs[1] = {arg};
                    ret = build_dunder_call(tc, call, recv, aargs, 1, dunder,
                                            dlen, NULL,
                                            NULL); /* records the CALL's type */
                    mut_stmt->b = call;
                    mut_stmt->op = VELO_TOK_ASSIGN;
                }
                if (!tc->failed && !assignable(ret, cur->flow.ty)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                            "'%s' returns %s, which cannot assign back to "
                            "the %s target of the augmented assignment",
                            dunder, tn(ret), tn(cur->flow.ty));
                }
                return; /* the target keeps its type */
            }
        }
        if (aug_binop == VELO_TOK_PLUS && cur->flow.ty.kind == TY_STRING &&
            rhs.kind == TY_STRING) {
            aug_str_sugar(tc, stmt, cur->flow.ty);
            return; /* the target keeps its type */
        }
        if (aug_binop == VELO_TOK_STAR && cur->flow.ty.kind == TY_STRING &&
            rhs.kind == TY_INT) {
            aug_plain_sugar(tc, stmt, VELO_TOK_STAR, cur->flow.ty);
            return; /* the target keeps its type */
        }
        if ((aug_binop == VELO_TOK_PIPE || aug_binop == VELO_TOK_AMP ||
             aug_binop == VELO_TOK_CARET) &&
            both_flags_enums(cur->flow.ty, rhs)) {
            aug_plain_sugar(tc, stmt, aug_binop, cur->flow.ty);
            return; /* the target keeps its type */
        }
        if (cur->flow.ty.kind == TY_SHARED_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "a %s has no in-place operators; append() adds an "
                    "element, extend() a List",
                    tn(cur->flow.ty));
            return;
        }
        if (!is_number(cur->flow.ty) || !is_number(rhs)) {
            /* Name only the dunder THIS operator dispatches — telling a
             * `-=` author to define __add__ they already wrote was the
             * review's finding 2. */
            /* Same three-way honesty test as the binary arms, and the
             * @extern half was latent here too (review): an `@extern` struct
             * cannot have methods, so naming one is advice the language
             * refuses. Kept as its own rendering rather than routed through
             * arith_dunder_hint because the wording differs (TARGET, not left
             * operand) and `+=`/`-=` are not binary-operator tokens. */
            bool can_define = cur->flow.ty.kind == TY_STRUCT &&
                              cur->flow.ty.sdecl != NULL &&
                              !struct_is_extern(cur->flow.ty.sdecl) &&
                              dunder_of_binop(aug_binop) != NULL;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "augmented assignment requires numbers%s%s%s%s",
                    can_define ? " (or a struct target defining " : "",
                    can_define ? dunder_of_binop(aug_binop) : "",
                    can_define ? ")" : "",
                    cur->flow.ty.kind == TY_OPTIONAL
                        ? "; the target is an optional: test it, then "
                          "write `x = x + …`"
                        : "");
            return;
        }
        if (!aug_operands_ok(tc, stmt, cur->flow.ty, rhs)) {
            return;
        }
        type_t sum;
        if (aug_sum_narrows(aug_binop, cur->flow.ty, rhs, &sum)) {
            /* An annotated local refuses. An INFERRED one was
             * rewritten to the plain form above, so reaching here with it
             * means the quiet probe and this check disagreed on the RHS:
             * refuse loudly rather than store a narrowing sum. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                    "cannot assign %s to '%.*s' of type %s%s", tn(sum),
                    (int)target->text_len, target->text, tn(cur->flow.ty),
                    cur->flow.annotated ? "" : " (internal: gitea #810)");
        }
        return; /* the target keeps its type */
    }
    if (cur == NULL) {
        /* A NEW binding `x = []` / `= {}` / `= ()` from an empty literal infers
         * an untyped container — require the element type be named. (A bare
         * `x = e` with no `:` is an ASSIGN, not a LET, so this is the path a
         * plain `x = []` takes; a reassignment to an existing typed local hits
         * the cur != NULL branch below and takes that type, so it's fine.) */
        if (is_unnamed_empty_container(tc, stmt->b)) {
            fail_unnamed_container_binding(tc, stmt, stmt->b, TY_ANY,
                                           target->text, (int)target->text_len);
            return;
        }
        if (tc->types != NULL && !tc->failed) {
            ty_kind_t k = unnamed_container_kind(rhs);
            if (k != TY_ANY) {
                fail_unnamed_container_binding(
                    tc, stmt, stmt->b, k, target->text, (int)target->text_len);
                return;
            }
        }
        sym_define(tc, target->text, target->text_len, rhs, false,
                   false); /* infer */
        sym_set_owns_handle(tc, target->text, target->text_len,
                            handle_expr_owns(tc, stmt->b));
        sym_set_frozen(tc, target->text, target->text_len,
                       tc_bind_frozen(tc, stmt->b, rhs, false, target));
        return;
    }
    if (cur->flow.annotated) {
        /* A declared local is fixed to its type. */
        if (!assignable(rhs, cur->flow.ty)) {
            if (cur->flow.poisoned) {
                /* after a join that left the name at different
                 * types, `flow.ty` is only whichever path's type survived in
                 * the slot -- not a type the author declared, so "of type
                 * <that>" is wrong. Say what is true; the same words as the
                 * read guard (sym_read_blocked). */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "cannot assign %s to '%.*s': it has no single type "
                        "here (different paths reach this assignment with "
                        "different types; bind it again before use)",
                        tn(rhs), (int)target->text_len, target->text);
            } else {
                char hint[256];
                tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                        "cannot assign %s to '%.*s' of type %s%s", tn(rhs),
                        (int)target->text_len, target->text, tn(cur->flow.ty),
                        tc_set_bulk_assign_hint(stmt->b, target, rhs,
                                                cur->flow.ty, hint,
                                                sizeof hint));
            }
        } else {
            mark_widen(stmt->b, rhs, cur->flow.ty);
            /* A rebinding revives a moved name — this is the ONLY
             * path a `mut c: Socket = accept(s)` REBINDING `c = accept(s)`
             * takes (an ANNOTATED local's plain reassignment never reaches
             * sym_define, unlike a fresh LET), so the revive has to live
             * here too or a legitimate "accept again, spawn again" program
             * stays rejected forever after its first spawn. Same reasoning
             * for `maybe_unassigned`: a plain `n = 5`
             * reassignment is JUST as much a fresh, definite binding as a
             * `mut n: int = 5` LET is — sym_define clears it there, so this
             * path (the only one an ANNOTATED local's reassignment ever
             * takes) must clear it too, or a re-assigned name stays
             * un-diagnosably stuck maybe-unassigned from whatever branch
             * state it merged into before this statement.
             *
             * `poisoned` does NOT clear here,
             * unlike sym_define's fresh-LET path: `assignable(rhs, cur->ty)`
             * above validates the NEW value only against `cur->ty` — the
             * type ONE of the poisoned paths happened to leave behind, not
             * a fact about what every reader downstream is entitled to
             * assume. `if c: b: Box[int]=... else: b: Box[str]=...` then
             * `b = Box(5)` measured `cur->ty` as whichever arm sym_merge's
             * aligned-index slot last held (Box[str]) and validated the
             * unrelated Box[int] `rhs` against exactly that stale type,
             * accepting a program the emitter cannot compile (assigning a
             * `Box___G___int *` through a `Box___G___str *` C variable) —
             * clearing poisoned here would have silenced the one check that
             * catches it. Once poisoned, a name stays poisoned until an
             * UNANNOTATED path re-infers it fresh (sym_define, or the
             * un-annotated branch below), never through a plain assignment
             * to an already-fixed type. */
            assign_rebind(tc, cur, stmt->b, target, TC_REBIND_FIXED,
                          cur->flow.ty, rhs);
        }
        return;
    }
    if (fail_defer_retype(tc, stmt, cur, rhs)) {
        return;
    }
    /* THE BINDING STAMP: the target IDENT carries the type the
     * name is bound at AFTER this store -- for an inferred local the value's
     * own (`v = 5` after `v = mk_shape()` binds an int, never a store into
     * the sum's slot), except that a None into a slot that can hold None
     * keeps that slot's type (a None is a value of it; the store need not
     * move the name to new storage). Both backends bind by this stamp. It is
     * a node stamp, not a flow fact: it reads the binding's type as the
     * rebind (below) leaves it, so the retype rule stays the table's one
     * copy; only the None test reads the slot's type before the store. */
    bool keeps_slot = rhs.kind == TY_NONE && assignable(rhs, cur->flow.ty);
    /* An inferred local is re-typed on reassignment; it revives a moved
     * name and clears `maybe_unassigned` like the ANNOTATED arm above, whose
     * comment this mirrors (poisoned DOES clear here, unlike there: an
     * UNANNOTATED rebind re-infers a fresh, single type rather than merely
     * validating against a stale poisoned one, as a `let` does;
     * the `rebind` column's `define_clears`). */
    assign_rebind(tc, cur, stmt->b, target, TC_REBIND_INFERRED, rhs, rhs);
    if (!keeps_slot) {
        record_node_type(tc, target, cur->flow.ty);
    }
}

/* `del xs[i]` / `del xs[a:b:k]` on a List: the statement becomes a call of
 * the prelude's `_del_index` / `_del_slice` (the container-mutator rules
 * first: `mut`, const, frozen). */
static void
check_del_list(tc_t *tc, velo_ast_node_t *stmt, type_t xs)
{
    velo_ast_node_t *target = stmt->a;
    if (target->kind == VELO_AST_SLICE) {
        type_t bty[3];
        if (!slice_bounds_ok(tc, stmt, target, bty)) {
            return;
        }
        check_mutation_root(tc, target->a, stmt);
        if (tc->failed || tc->quiet) {
            return;
        }
        slice_rewrite(tc, stmt, xs, bty, NULL, scalar(TY_NONE),
                      VELO_PRELUDE_HELPER(del_slice), "_del_slice");
        return;
    }
    type_t iv = check_expr(tc, target->b);
    if (tc->failed) {
        return;
    }
    if (iv.kind != TY_INT && iv.kind != TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "a list index must be an integer, got %s", tn(iv));
        return;
    }
    check_mutation_root(tc, target->a, stmt);
    if (tc->failed || tc->quiet) {
        return;
    }
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, stmt, NULL, 0);
    velo_ast_node_t *callee = derive_named(VELO_AST_IDENT, stmt, "_del_index",
                                           (uint32_t)strlen("_del_index"));
    velo_ast_node_t *xs_n = target->a;
    velo_ast_node_t *idx = target->b;
    if (call == NULL || callee == NULL ||
        !ast_items_append(&call->items, xs_n) ||
        !ast_items_append(&call->items, idx)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, stmt, "out of memory");
        return;
    }
    call->a = callee;
    target->a = NULL;
    target->b = NULL;
    stmt->a = call;
    velo_ast_free(target);
    stmt->kind = VELO_AST_EXPR_STMT;
    size_t narmed = tc->narmed;
    tc_arm_checked_arg(tc, xs_n, xs);
    tc_arm_checked_arg(tc, idx, iv);
    type_t rt = call_prelude_helper(tc, call, VELO_PRELUDE_HELPER(del_index),
                                    "_del_index");
    tc->narmed = narmed;
    record_node_type(tc, call, rt);
}

/* `del d[k]` (VELO_AST_DEL): a Dict entry, a List element or a List slice.
 * Every other target is refused by name, saying what is supported. The
 * container is mutated in place, so its root obeys the container-mutator
 * rules (`mut`, const, frozen), as `s.remove(x)` does for a Set. */
void
check_del(tc_t *tc, const velo_ast_node_t *stmt_c)
{
    velo_ast_node_t *stmt = (velo_ast_node_t *)stmt_c;
    static const char supported[] =
        "del supports a Dict entry `del d[k]`, a List element `del xs[i]` "
        "and a List slice `del xs[a:b]`";
    const velo_ast_node_t *target = stmt->a;
    if (stmt->items.count > 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "del takes one target: %s (write one del per entry)",
                supported);
        return;
    }
    if (target == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt, "%s", supported);
        return;
    }
    switch (target->kind) {
    case VELO_AST_INDEX:
    case VELO_AST_SLICE:
        break;
    case VELO_AST_IDENT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del the name '%.*s': %s", (int)target->text_len,
                target->text, supported);
        return;
    case VELO_AST_ATTR:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del the attribute '%.*s': %s", (int)target->text_len,
                target->text, supported);
        return;
    default:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del this expression: %s", supported);
        return;
    }
    reject_const_mutation(tc, target->a, stmt); /* pre-fold, as `d[k] = v` */
    if (tc->failed) {
        return;
    }
    type_t base = check_expr(tc, target->a);
    if (tc->failed || (target->kind == VELO_AST_INDEX &&
                       reject_multi_arg_bracket(tc, target, base))) {
        return;
    }
    if (base.kind == TY_LIST) {
        check_del_list(tc, stmt, base);
        return;
    }
    if (target->kind == VELO_AST_SLICE) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt, "cannot del a slice of %s: %s",
                tn(base), supported);
        return;
    }
    if (tc_kind_is_shared(base.kind)) {
        tc_shared_del(tc, stmt, base);
        return;
    }
    if (base.kind == TY_SERVED_DICT) {
        tc_served_del(tc, stmt, base);
        return;
    }
    if (base.kind == TY_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del from a Set: %s (a Set removes an element with "
                "remove())",
                supported);
        return;
    }
    if (base.kind != TY_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del an element of %s: %s", tn(base), supported);
        return;
    }
    type_t key = check_expr(tc, target->b);
    if (tc->failed) {
        return;
    }
    if (base.key != NULL && !assignable(key, deref_or_any(base.key))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt, "dict key expects %s, got %s",
                tn(deref_or_any(base.key)), tn(key));
        return;
    }
    record_node_type(tc, target, deref_or_any(base.elem));
    check_mutation_root(tc, target->a, stmt); /* a mut Dict */
}
