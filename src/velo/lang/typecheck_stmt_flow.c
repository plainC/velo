/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_stmt_flow.c
 * @brief Checker: the loop stack, divergence, match totality and the
 * effect-free lint.
 *
 * The effect-free statement lint, the loop stack and the loop re-check
 * bookkeeping, statement divergence and match totality.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/token.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_stmt_internal.h"

/* Could @p node have been the TARGET of an assignment — i.e. is `<node> == e` a
 * plausible typo for `<node> = e`? The three assignable forms: a name, a field,
 * an element. */
bool
is_assign_target(const velo_ast_node_t *node)
{
    return node != NULL &&
           (node->kind == VELO_AST_IDENT || node->kind == VELO_AST_ATTR ||
            node->kind == VELO_AST_INDEX);
}

/* Can evaluating @p node have NO effect a program could observe — neither a
 * side effect nor a fault? Such an expression, used as a statement, is dead:
 * its value is computed and thrown away, and nothing else happens.
 *
 * Deliberately CONSERVATIVE, because the lint's claim ("has no effect") must be
 * true. An expression that can FAULT is not a no-op — it can abort the program
 * — so an index (`xs[i]` may be out of range), a field read (`p.x` on a None
 * reference), and division/modulo (by zero) are NOT counted, even though as
 * statements they are equally pointless. A call is never counted: it can do
 * anything. That also keeps a hole-FUL f-string live, since its desugar calls
 * `str()` on each hole.
 */
/* Queue operand @p n of an effect-free candidate (a missing one is not). */
static void
effect_free_operand(velo_ast_walk_t *walk, const velo_ast_node_t *n, void *ctx)
{
    if (n == NULL) {
        *(bool *)ctx = false;
        velo_ast_walk_stop(walk);
        return;
    }
    velo_ast_walk_push(walk, n, 0);
}

static void
effect_free_node(velo_ast_walk_t *walk, const velo_ast_node_t *node,
                 uintptr_t tag, void *ctx)
{
    (void)tag;
    switch (node->kind) {
    /* Literal kinds, listed one per line so a new one is added deliberately. */
    // NOLINTNEXTLINE(bugprone-branch-clone)
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_DURATION:
    case VELO_AST_IDENT:
    case VELO_AST_CHAIN_REF:
        /* A literal, reading a name the checker already proved bound, or a
         * chain operand already evaluated. */
        return;
    case VELO_AST_LAMBDA:
        return; /* naming a function does not run it */
    case VELO_AST_UNARY:
        effect_free_operand(walk, node->a, ctx);
        return;
    case VELO_AST_BINARY:
        /* Every operator EXCEPT the ones that can RAISE on a bad operand — and
         * they are not only the obvious divisions: `**` rejects a negative
         * exponent on an int base, and `<<` / `>>` reject a shift outside
         * [0, 63]. Each of those aborts the program, which is emphatically an
         * effect. */
        switch (node->op) {
        case VELO_TOK_SLASH:      /* / — zero divisor */
        case VELO_TOK_SLASHSLASH: /* // — zero divisor */
        case VELO_TOK_PERCENT:    /* % — zero divisor */
        case VELO_TOK_STARSTAR:   /* ** — negative exponent on an int base */
        case VELO_TOK_SHL:        /* << — shift amount out of [0, 63] */
        case VELO_TOK_SHR:        /* >> — shift amount out of [0, 63] */
            break;
        default:
            effect_free_operand(walk, node->a, ctx);
            effect_free_operand(walk, node->b, ctx);
            return;
        }
        break;
    case VELO_AST_CHAIN:
        for (size_t i = 0; i < node->items.count; i++) {
            effect_free_operand(walk, node->items.items[i], ctx);
        }
        return;
    default:
        /* A call, an index, a field read, await/spawn/select, a comprehension —
         * anything that can act or raise. Conservative by default: a construct
         * added later is live until someone proves otherwise.
         *
         * A LIST/TUPLE/SET/DICT literal of effect-free elements is provably
         * effect-free too (there is no repetition operator and construction
         * cannot raise), so `[1, 2]` as a statement is silently accepted. That
         * omission is deliberate, not an oversight: it is a safe false
         * negative, and flagging it is a one-case extension whenever someone
         * wants it. */
        break;
    }
    *(bool *)ctx = false;
    velo_ast_walk_stop(walk);
}

bool
expr_is_effect_free(const velo_ast_node_t *node)
{
    bool ok = node != NULL;
    if (ok && velo_ast_walk(node, 0, effect_free_node, &ok)) {
        ok = false;
    }
    return ok;
}

/* Push @p node (a FOR/WHILE) onto the LOOP STACK for its body's duration,
 * its jumps folding into @p edges.
 * Returns true on success; false only on overflow or a duplicate label among
 * the ENCLOSING loops ("label 'x' is already used by an enclosing
 * loop") — both cases already tc_fail'd, so the caller must NOT walk the
 * body unpushed, mirroring the Domain-name push a few cases below: an
 * unpushed walk would resolve an inner break/continue target against the
 * WRONG frame rather than against this one. */
bool
tc_loop_push(tc_t *tc, const velo_ast_node_t *node, tc_loop_edges_t *edges)
{
    if (tc->n_loops >= (int)(sizeof tc->loops / sizeof tc->loops[0])) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "loops nested too deeply (max %d)",
                (int)(sizeof tc->loops / sizeof tc->loops[0]));
        return false;
    }
    if (node->label != NULL) {
        for (int i = 0; i < tc->n_loops; i++) {
            if (tc->loops[i].label != NULL &&
                tc->loops[i].label_len == node->label_len &&
                memcmp(tc->loops[i].label, node->label, node->label_len) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "label '%.*s' is already used by an enclosing loop",
                        (int)node->label_len, node->label);
                return false;
            }
        }
    }
    tc->loops[tc->n_loops].label = node->label;
    tc->loops[tc->n_loops].label_len = node->label_len;
    /* record parallel-ness and the symbol-table boundary. The push
     * runs AFTER the loop variable is bound in every FOR/WHILE branch, so
     * @c nsyms here is "everything visible entering the body" — the frontier
     * check_mutation_root compares a mutated root against. */
    tc->loops[tc->n_loops].is_parallel = node->is_parallel;
    tc->loops[tc->n_loops].boundary = tc->nsyms;
    tc->loops[tc->n_loops].edges = edges;
    tc->n_loops++;
    return true;
}

/* Pop the loop level tc_loop_push most recently pushed. Never call this
 * unless the matching push returned true. */
void
tc_loop_pop(tc_t *tc)
{
    tc->n_loops--;
}

/* Push the loop and check its body once more. the re-check runs
 * after sym_merge re-added pass 1's body locals (and a FOR's loop var), so a
 * fresh push would set the parallel boundary too high (E+bodylocals) and
 * misclassify a loop-local as an outer write: reuse pass 1's boundary. */
static void
loop_recheck_body(tc_t *tc, const tc_loop_repass_t *rp)
{
    if (!tc->failed && tc_loop_push(tc, rp->node, rp->edges)) {
        if (rp->node->is_parallel) {
            tc->loops[tc->n_loops - 1].boundary = rp->pf_boundary;
        }
        check_block(tc, rp->body);
        tc_loop_pop(tc);
    }
}

/* A WHILE's head: the condition, under the current table. It re-runs on
 * every pass (a `continue` goes to it first), so a move in it is checked
 * against the head state like any statement of the body. The
 * state after it is kept for the loop's exit. */
void
while_check_head(tc_t *tc, tc_loop_repass_t *rp)
{
    /* The condition re-runs after every body pass, so a lambda in it must
     * not trust a held concrete type the body may rebind. */
    tc->conc_off++;
    type_t wcond = check_expr(tc, rp->node->a);
    tc->conc_off--;
    require_bool_cond(tc, wcond, rp->node->a, "a 'while' condition");
    sym_snap_free(&rp->post_cond);
    sym_snap(tc, &rp->post_cond);
    /* the body runs on the condition's true edge */
    tc_narrow_cond(tc, rp->node->a, true);
}

/* A WHILE's re-check pass. The condition IS the loop head (a `continue`
 * goes to it first), so it is re-checked under the head state too. */
void
while_recheck(tc_t *tc, void *ctx)
{
    tc_loop_repass_t *rp = ctx;
    while_check_head(tc, rp);
    loop_recheck_body(tc, rp);
}

/* a loop variable inherits its ITERABLE's root (design
 * 1.3): an element of a frozen value is frozen, of a fresh value or of a
 * `mut` root not. Asked BEFORE the loop variables are defined (for_var_
 * frozen), because a variable may shadow the iterable's root (`for yss in
 * yss`); set after each define (for_var_set_frozen, @p ty the variable's
 * type: only a freezable one records it). Read by the FOR arm and its
 * re-check pass. */
tc_frozen_t
for_var_frozen(tc_t *tc, const velo_ast_node_t *loop, type_t elem)
{
    /* `borrowed` stays: a `mut` alias of it reads it (D7). */
    return tc_expr_frozen_member(tc, loop->b, 1, elem);
}

/* for_var_frozen for the VALUE variable of `for k, v in d` (of type @p vt):
 * a Dict's value is not one of its keys (DEC-1405). */
tc_frozen_t
for_pair_value_frozen(tc_t *tc, const velo_ast_node_t *loop, type_t vt)
{
    bool hidden = tc_keys_hide(tc);
    tc_frozen_t f = tc_expr_frozen_member(tc, loop->b, 1, vt);
    tc_keys_show(tc, hidden);
    return f;
}

void
for_var_set_frozen(tc_t *tc, tc_frozen_t f, const char *name, uint32_t len,
                   type_t ty)
{
    if (tc_type_freezable(ty)) {
        sym_set_frozen(tc, name, len, f);
    }
}

/* A FOR's re-check pass: the header binds the loop var(s) afresh. */
void
for_recheck(tc_t *tc, void *ctx)
{
    const tc_loop_repass_t *rp = ctx;
    const velo_ast_node_t *node = rp->node;
    tc_frozen_t lf = for_var_frozen(tc, node, rp->elem);
    tc_frozen_t lv =
        rp->dict_pair ? for_pair_value_frozen(tc, node, rp->pair_elem) : lf;
    sym_define_at(tc, node, node->text, node->text_len, rp->elem, false, false);
    for_var_set_frozen(tc, lf, node->text, node->text_len, rp->elem);
    if (rp->dict_pair) {
        const velo_ast_node_t *v = node->items.items[0];
        sym_define_at(tc, v, v->text, v->text_len, rp->pair_elem, false, false);
        for_var_set_frozen(tc, lv, v->text, v->text_len, rp->pair_elem);
    }
    loop_recheck_body(tc, rp);
}

/* True when `for a, b in xs` over `pre`-typed elements is a STRUCT
 * projection rather than the tuple unpack this fence
 * already admits: a struct element with no `__getitem__` (a struct that
 * defines one keeps dispatching through it, exactly as the INDEX-site
 * projection does — sugar never overrides a user method). An opaque
 * `@extern` handle has no field list and is excluded the same way. */
bool
loop_unpack_is_struct(type_t pre)
{
    return pre.kind == TY_STRUCT && pre.sdecl != NULL &&
           !struct_is_extern(pre.sdecl) &&
           method_lookup(pre.sdecl, "__getitem__", 11) == NULL;
}

/* The type of loop-unpack position @p i of a `pre`-typed element — a
 * heterogeneous TUPLE's per-position array, unchanged, or a
 * STRUCT's declared field @p i, resolved exactly as the INDEX-site
 * projection resolves it (struct type params in scope, this instance's type
 * arguments substituted in). This is not a query the projection could reuse
 * directly: there is no INDEX node here yet to visit — the rewrite below
 * builds one AFTER this type is used to bind the target, and it is that
 * later, separate re-check of the built `<tmp>[i]` that lands on the
 * INDEX-site arm. */
type_t
loop_unpack_pos_type(tc_t *tc, const velo_ast_node_t *node, type_t pre,
                     size_t i)
{
    if (loop_unpack_is_struct(pre)) {
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = pre.sdecl->c;
        type_t ft = tc_field_type(tc, pre.sdecl->items.items[i]);
        tc->tparam_scope = saved;
        /* b comes from tc's binding-scratch pool. */
        tvar_binding_t *b = tc_bindings_push(tc);
        if (b == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        int nb = struct_instance_bindings(&pre, b);
        type_t rt = subst(tc, ft, b, nb);
        tc_bindings_pop(tc);
        return rt;
    }
    return deref_or_any(pre.elems[i]);
}

/* DEFINITE ASSIGNMENT: true if executing @p n is guaranteed to
 * leave its ENCLOSING ARM without falling through to whatever statement
 * follows it there -- so a name that arm alone binds can never reach a join
 * point through it, and the branch merge (sym_merge) must not require the
 * OTHER, surviving arm to have bound it too.
 *
 * This is the ASSIGNMENT-side analogue of stmt_terminates (see its doc,
 * check_definite_return's helper) but a DIFFERENT, wider question: that one
 * asks "does this exit the whole task/method", which is too narrow here — a
 * `break`/`continue` never exits the task, but it just as surely means the
 * code lexically following it in the same arm never runs, and everything
 * bound only up to that point in the arm is just as unreachable afterward.
 * Kept as its own pair of functions (mirroring block_terminates/
 * stmt_terminates in shape) rather than widening those: check_definite_return
 * really does want task-exit-only — a `while` whose body always breaks is not
 * "returning" for THAT rule, but the fall-through right after the break is
 * still unreachable for THIS one.
 *
 * Conservative the SAME direction as stmt_terminates: an unlisted statement
 * kind falls through (returns false), so an unmodeled shape is only ever
 * UNDER-recognized as diverting — which means sym_merge still runs its
 * ordinary "both sides live" logic for it, so a name is at worst flagged
 * `maybe_unassigned` when it was actually always assigned (an over-strict,
 * diagnosable compile error), never the reverse.
 *
 * Callers MUST check this only after the arm has actually been checked
 * (check_block/check_stmt already ran on it) — a nested MATCH's enum-
 * totality flag (`m->flag`) is stamped during that check, and reading it
 * beforehand would silently see the zero-initialized default.
 *
 * the definition itself now lives in ast.c
 * (velo_ast_stmt_diverts/velo_ast_block_diverts/velo_ast_match_diverts)
 * rather than here, because codegen.c's lower_native_match must exclude the
 * SAME diverting arms from its own C-variable fold (sym_merge here already
 * does — a diverting arm's exit never reaches this file's `acc`) or the two
 * can disagree about which arms even participate in a name's post-match
 * type/allocation, the same "one predicate, not a drifted second copy"
 * reasoning match_is_total already uses. These two are
 * thin wrappers that pass the task's fault rule (tc->fault_rule). */
bool
stmt_diverts(const tc_t *tc, const velo_ast_node_t *n)
{
    return velo_ast_stmt_diverts(n, tc->fault_rule);
}

/* True if the BLOCK @p blk is guaranteed to divert (see stmt_diverts) before
 * falling off its end — any diverting statement makes the rest of the block
 * unreachable. Thin wrapper — see stmt_diverts's doc. */
bool
block_diverts(const tc_t *tc, const velo_ast_node_t *blk)
{
    return velo_ast_block_diverts(blk, tc->fault_rule);
}

/* DEFINITE ASSIGNMENT: true if `match` @p m is guaranteed to run
 * SOME arm — an unguarded wildcard/capture arm anywhere among its arms
 * (position does not matter for COVERAGE, only for which one wins), or
 * `m->flag` (enum totality, see enum_match_is_total, an irrefutable tuple
 * arm, or a sum subject with an unconditional arm per variant beside an
 * unguarded `case None:`). Unlike
 * match_diverts/match_terminates, this does NOT require any arm to
 * divert/terminate — it is the narrower "some arm always fires" half of
 * that question, on its own, and both of those are defined in terms of it.
 *
 * the definition itself now lives in ast.c
 * (velo_ast_match_is_total) rather than here, because codegen.c's
 * lower_native_match must fold its own C-variable allocations by the SAME
 * totality fact this function's own doc explains below — a second, drifted
 * copy in codegen.c is exactly the "arm_is_catch_all read from three places"
 * trap already named once. This is a thin wrapper so the three
 * call sites below (and their own doc comments) need no further edit.
 *
 * WHY THIS EXISTS, separately: check_stmt's own MATCH case always merges the
 * live arms' fold against the pre-match ENTRY state (the "no arm matched"
 * fall-through), because match is Python-style with no exhaustiveness
 * requirement in general (docs/lang/README.md) — a guard can be false, a
 * pattern can fail to match. But `entry` never has a name first bound
 * INSIDE an arm, so without this check, a name bound in EVERY arm (including
 * a trailing `case _:`) was flagged maybe_unassigned anyway, because the
 * checker cannot tell "every arm assigns it" apart from "some arm might not
 * run at all" — the entry-merge conflates them. When the match IS total,
 * `entry`'s fall-through is provably unreachable, so folding it in would
 * only manufacture that false positive; the live-arm fold alone (which DOES
 * still require every arm to agree) is the whole, correct answer. */
bool
match_is_total(const velo_ast_node_t *m)
{
    return velo_ast_match_is_total(m);
}

/* True if pattern @p pat always matches a value of type @p t: a capture or
 * wildcard, or a sequence pattern over a TUPLE of exactly its arity whose
 * every sub-pattern is itself irrefutable for its position's type.
 * A LIST is never irrefutable by a fixed-length pattern (its length
 * is unknown), and a literal/struct/refine/mapping pattern can fail. An
 * or-pattern is irrefutable when one of its alternatives is. */
bool
pattern_irrefutable_for(type_t t, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_WILDCARD || pat->aux == VELO_AST_PAT_CAPTURE) {
        return true;
    }
    if (pat->aux == VELO_AST_PAT_OR) {
        /* An or-pattern matches whatever any alternative does: one
         * irrefutable alternative (a tuple of `_` positions) makes it so. */
        for (size_t i = 0; i < pat->items.count; i++) {
            if (pattern_irrefutable_for(t, pat->items.items[i])) {
                return true;
            }
        }
        return false;
    }
    if (pat->aux != VELO_AST_PAT_SEQUENCE || t.kind != TY_TUPLE ||
        t.elems == NULL || pat->items.count != t.nelems) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (!pattern_irrefutable_for(deref_or_any(t.elems[i]),
                                     pat->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* True if some UNGUARDED arm of match @p m is an irrefutable sequence
 * pattern (or an or-pattern with an irrefutable alternative) for @p subj: the
 * match is then TOTAL, so it rides the same MATCH `flag` the enum-totality
 * proof does and velo_ast_match_is_total (the one shared reader, checker +
 * codegen) sees it. Bare wildcard/capture arms are velo_ast_match_is_total's
 * own case. */
bool
match_has_irrefutable_tuple_arm(type_t subj, const velo_ast_node_t *m)
{
    for (size_t i = 0; i < m->items.count; i++) {
        const velo_ast_node_t *arm = m->items.items[i];
        if (arm != NULL && arm->b == NULL && arm->a != NULL &&
            pattern_irrefutable_for(subj, arm->a)) {
            return true;
        }
    }
    return false;
}

/* TUPLE-MATCH TOTALITY: do the unguarded arms of a match over a TUPLE take
 * every value, as a set, where no one arm does (`case (A(x), _):` beside
 * `case (B(x), _):` and `case (None, _):`)? The usefulness walk over a
 * pattern matrix: the first column's type is split into its constructors and
 * each must be taken by some row, the rest of the row recursing.
 *
 * A position's constructors are: a sum's variants plus None and a struct's
 * one plus None (a struct/sum slot takes None, see match_terminates), a
 * non-@flags enum's members (an enum slot refuses None), True and False, and
 * a nested tuple's positions spliced in. A variant is taken only by a pattern
 * with `_`/capture fields or `case V as v:` (tc_pattern_takes_variant), never
 * by one testing a field. Any other type (int, str, an optional, a
 * refinement) is taken only by `_` or a plain capture, and a refinement
 * capture never counts, as a guard would not. Conservative throughout: an
 * unmodelled shape only drops a row, so the answer can only be a refusal the
 * user resolves with `case _:`, never a fall-through that was called dead.
 * Bounded by a step budget (exceeded = not total) since a product of
 * constructor sets grows exponentially. */
enum { TUPLE_TOTAL_BUDGET = 4096 };

/* A pattern matrix: @c nrows rows of @c ncols cells, row-major. A NULL cell
 * is the wildcard a tuple-wide `_` expands into. */
typedef struct {
    const velo_ast_node_t **cells;
    size_t nrows;
    size_t cap;
    size_t ncols;
} tt_mat_t;

static bool
tt_is_wild(const velo_ast_node_t *p)
{
    return p == NULL || (p->kind == VELO_AST_PATTERN &&
                         (p->aux == VELO_AST_PAT_WILDCARD ||
                          p->aux == VELO_AST_PAT_CAPTURE) &&
                         !pattern_has_refine(p));
}

/* Append the row @p head (@p nhead cells, NULL = all wildcards) followed by
 * @p tail. False on allocation failure. */
static bool
tt_push(tt_mat_t *m, const velo_ast_node_t *const *head, size_t nhead,
        const velo_ast_node_t *const *tail, size_t ntail)
{
    if (m->nrows == m->cap) {
        size_t cap = m->cap == 0 ? 8 : m->cap * 2;
        size_t width = m->ncols == 0 ? 1 : m->ncols;
        const velo_ast_node_t **cells = (const velo_ast_node_t **)realloc(
            (void *)m->cells, cap * width * sizeof *cells);
        if (cells == NULL) {
            return false;
        }
        m->cells = cells;
        m->cap = cap;
    }
    const velo_ast_node_t **row = m->cells + m->nrows * m->ncols;
    for (size_t i = 0; i < nhead; i++) {
        row[i] = head != NULL ? head[i] : NULL;
    }
    for (size_t i = 0; i < ntail; i++) {
        row[nhead + i] = tail[i];
    }
    m->nrows++;
    return true;
}

/* Append one row per alternative of or-pattern @p head (nested ones
 * flattened), each followed by @p tail. */
static bool
tt_push_alts(tt_mat_t *m, const velo_ast_node_t *head,
             const velo_ast_node_t *const *tail, size_t ntail)
{
    if (head != NULL && head->kind == VELO_AST_PATTERN &&
        head->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < head->items.count; i++) {
            if (!tt_push_alts(m, head->items.items[i], tail, ntail)) {
                return false;
            }
        }
        return true;
    }
    return tt_push(m, &head, 1, tail, ntail);
}

/* How many constructors a position of type @p t has; 0 = not a finite set
 * (only a wildcard takes it). */
static size_t
tt_ctor_count(type_t t)
{
    if (t.refine != NULL) {
        return 0;
    }
    switch (t.kind) {
    case TY_BOOL:
        return 2;
    case TY_ENUM:
        return t.sdecl != NULL && !enum_is_flags(t.sdecl) ? t.sdecl->items.count
                                                          : 0;
    case TY_STRUCT:
        return t.sdecl != NULL ? 2 : 0;
    case TY_SUM:
        return t.sdecl != NULL && t.sdecl->kind == VELO_AST_SUM_DECL
                   ? t.sdecl->items.count + 1
                   : 0;
    default:
        return 0;
    }
}

/* Does pattern @p p (no or-pattern, no wildcard) take every value of
 * constructor @p i of @p t (the last of a struct or sum is None)? */
static bool
tt_takes_ctor(tc_t *tc, type_t t, size_t i, const velo_ast_node_t *p)
{
    if (p->kind != VELO_AST_PATTERN) {
        return false;
    }
    switch (t.kind) {
    case TY_BOOL:
        return p->aux == VELO_AST_PAT_LITERAL && p->a != NULL &&
               p->a->kind == VELO_AST_BOOL && p->a->flag == (i == 0);
    case TY_ENUM:
        return tc_pattern_names_member(tc, t.sdecl, p, t.sdecl->items.items[i]);
    case TY_STRUCT:
        return i == 0 ? tc_pattern_takes_variant(tc, p, t.sdecl)
                      : velo_ast_pattern_is_none(p);
    case TY_SUM: {
        if (i == t.sdecl->items.count) {
            return velo_ast_pattern_is_none(p);
        }
        const velo_ast_node_t *v = t.sdecl->items.items[i];
        return tc_pattern_takes_variant(tc, p,
                                        t.sdecl->op == VELO_TOK_KW_ERROR
                                            ? v->resolved_decl
                                            : v->named_decl);
    }
    default:
        return false;
    }
}

static bool tt_exhausted(tc_t *tc, int *budget, const tt_mat_t *m,
                         const type_t *cols);

/* Splice tuple column 0 (type @p t) of @p flat into its positions. */
static bool
tt_split_tuple(tc_t *tc, int *budget, const tt_mat_t *flat, type_t t,
               const type_t *cols)
{
    size_t k = t.nelems;
    size_t rest = flat->ncols - 1;
    type_t *sub_cols = malloc((k + rest + 1) * sizeof *sub_cols);
    tt_mat_t sub = {.ncols = k + rest};
    bool ok = sub_cols != NULL;
    for (size_t i = 0; ok && i < k; i++) {
        sub_cols[i] = deref_or_any(t.elems[i]);
    }
    for (size_t i = 0; ok && i < rest; i++) {
        sub_cols[k + i] = cols[1 + i];
    }
    for (size_t r = 0; ok && r < flat->nrows; r++) {
        const velo_ast_node_t *const *row = flat->cells + r * flat->ncols;
        const velo_ast_node_t *h = row[0];
        if (tt_is_wild(h)) {
            ok = tt_push(&sub, NULL, k, row + 1, rest);
        } else if (h->kind == VELO_AST_PATTERN &&
                   h->aux == VELO_AST_PAT_SEQUENCE && h->items.count == k) {
            ok = tt_push(&sub, (const velo_ast_node_t *const *)h->items.items,
                         k, row + 1, rest);
        }
    }
    ok = ok && tt_exhausted(tc, budget, &sub, sub_cols);
    free((void *)sub.cells);
    free(sub_cols);
    return ok;
}

/* Is every value of the column types @p cols taken by some row of @p m? */
static bool
tt_exhausted(tc_t *tc, int *budget, const tt_mat_t *m, const type_t *cols)
{
    if (tc->failed || --*budget < 0) {
        return false;
    }
    if (m->ncols == 0 || m->nrows == 0) {
        return m->nrows > 0;
    }
    size_t rest = m->ncols - 1;
    tt_mat_t flat = {.ncols = m->ncols};
    bool ok = true;
    for (size_t r = 0; ok && r < m->nrows; r++) {
        const velo_ast_node_t *const *row = m->cells + r * m->ncols;
        ok = tt_push_alts(&flat, row[0], row + 1, rest);
    }
    type_t t = cols[0];
    if (ok && t.kind == TY_TUPLE && t.elems != NULL && t.refine == NULL) {
        ok = tt_split_tuple(tc, budget, &flat, t, cols);
        free((void *)flat.cells);
        return ok;
    }
    /* One pass per constructor, or one default pass when the type has none:
     * the rows whose head takes it, their head dropped. */
    size_t nc = tt_ctor_count(t);
    for (size_t c = 0; ok && c < (nc == 0 ? 1 : nc); c++) {
        tt_mat_t sub = {.ncols = rest};
        for (size_t r = 0; ok && r < flat.nrows; r++) {
            const velo_ast_node_t *const *row = flat.cells + r * flat.ncols;
            if (tt_is_wild(row[0]) ||
                (nc > 0 && tt_takes_ctor(tc, t, c, row[0]))) {
                ok = tt_push(&sub, NULL, 0, row + 1, rest);
            }
        }
        ok = ok && tt_exhausted(tc, budget, &sub, cols + 1);
        free((void *)sub.cells);
    }
    free((void *)flat.cells);
    return ok;
}

bool
tc_tuple_match_is_total(tc_t *tc, type_t subj, const velo_ast_node_t *m)
{
    if (subj.kind != TY_TUPLE || subj.elems == NULL || subj.refine != NULL) {
        return false;
    }
    tt_mat_t rows = {.ncols = 1};
    bool ok = true;
    for (size_t i = 0; ok && i < m->items.count; i++) {
        const velo_ast_node_t *arm = m->items.items[i];
        if (arm != NULL && arm->kind == VELO_AST_MATCH_CASE && arm->b == NULL &&
            arm->a != NULL) {
            const velo_ast_node_t *pat = arm->a;
            ok = tt_push(&rows, &pat, 1, NULL, 0);
        }
    }
    int budget = TUPLE_TOTAL_BUDGET;
    ok = ok && tt_exhausted(tc, &budget, &rows, &subj);
    free((void *)rows.cells);
    return ok;
}

/* Does @p n mention the identifier @p name anywhere (a read, a write, a
 * lambda body, an f-string hole)? Over-approximate on purpose: the defer
 * rule pins every local its body names. */
typedef struct {
    const char *name;
    uint32_t len;
} subtree_names_ident_q_t;

static velo_ast_visit_t
subtree_names_ident_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *name = ((subtree_names_ident_q_t *)ctx)->name;
    uint32_t len = ((subtree_names_ident_q_t *)ctx)->len;
    if (n->kind == VELO_AST_IDENT && n->text_len == len &&
        memcmp(n->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
subtree_names_ident(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    subtree_names_ident_q_t q = {name, len};
    return velo_ast_visit(n, subtree_names_ident_visit, &q);
}

/* The select-arm operand rule (3 for `readable`
 * DEC-546-1 for `case`): the operand is a plain NAME. The select re-polls its
 * arms on every wake, and a name is what both backends can re-read with no
 * re-evaluation to agree on (an inline `spawn` would spawn a new child per
 * wake on the VM). ONE predicate for both arm kinds; the native gate's
 * belt (codegen_gate_spawn.c native_select_ok, case arm; the readable arm's
 * lands in G2) asserts the same fact. */
bool
select_operand_is_name(const velo_ast_node_t *operand)
{
    return operand != NULL && operand->kind == VELO_AST_IDENT;
}
