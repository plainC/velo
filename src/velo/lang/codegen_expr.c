/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering: lower_native_expr dispatches on the node kind;
 * this file holds the entry points, the literals and the small arms. The other
 * arms live in the codegen_expr_*.c files, behind codegen_expr_arms_internal.h.
 * lower_native_expr_to lands a value in a sum / protocol / any slot. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h" /* velo_arena_alloc (a field read's record type) */
#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h" /* lower_eu_value */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/extern_ffi.h" /* fixed-width field classification */
#include "velo/lang/string.h"     /* velo_lang_parse_int_literal */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/types.h"

bool
cg_opt_payload_token(const cg_t *cg, const velo_ast_node_t *rhs, char *buf,
                     size_t cap)
{
    if (rhs->widen_float) {
        return snprintf(buf, cap, "f64") > 0;
    }
    return ct_token_buf(cg, rhs->rtype, buf, cap);
}

/* A value landing in a `T | None` slot (docs/optional-design.md DEC-OPT-5):
 * an optional passes through; a T wraps as `(velo_cgopt_<T>){true, v}`,
 * named from the VALUE's own type (an int widening into `float | None` is
 * marked widen_float by the checker); a None is the slot's zero record,
 * named from @p tt, the slot's type. */
static cx_node_t *
lower_optional_wrap(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                    const struct velo_lang_type *tt)
{
    if (rhs != NULL && ctype_of(rhs) == CT_OPTIONAL) {
        return lower_native_expr(cg, mod, rhs);
    }
    char name[192];
    if (rhs == NULL || rhs->kind == VELO_AST_NONE ||
        (rhs->rtype != NULL && rhs->rtype->kind == VELO_LT_NONE)) {
        if (tt == NULL || !opt_cname_buf(cg, tt, name, sizeof name)) {
            cg_fail(cg, rhs, VELO_CG_UNSUPPORTED,
                    "internal: a None reached an optional slot whose type "
                    "the emitter was not given");
            return cx_text(cg, "");
        }
        if (rhs != NULL && rhs->kind != VELO_AST_NONE) {
            /* a None-returning call: run it, then the absent record */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "("));
            cx_push(cg, seq, lower_native_expr(cg, mod, rhs));
            cx_push(cg, seq, cx_textf(cg, ", (%s){0})", name));
            return seq;
        }
        return cx_textf(cg, "(%s){0}", name);
    }
    char tok[160];
    if (!cg_opt_payload_token(cg, rhs, tok, sizeof tok)) {
        cg_fail(cg, rhs, VELO_CG_UNSUPPORTED,
                "an optional's payload could not be named natively");
        return cx_text(cg, "");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "(velo_cgopt_%s){true, ", tok));
    cx_push(cg, seq, lower_native_expr(cg, mod, rhs));
    cx_push(cg, seq, cx_text(cg, "}"));
    return seq;
}

cx_node_t *
lower_native_expr_to_t(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                       cg_ctype_t target, const struct velo_lang_type *tt)
{
    if (target == CT_OPTIONAL) {
        return lower_optional_wrap(cg, mod, rhs, tt);
    }
    if (target == CT_ERRUNION && rhs != NULL && ctype_of(rhs) != CT_ERRUNION &&
        cg_eu_value_role(tt, rhs) != CG_EU_NONE) {
        return lower_eu_value(cg, mod, tt, rhs); /* a stored result */
    }
    const struct velo_lang_type *rt = tsubst_resolve(tt);
    if (rt != NULL && rt->nullable && rhs != NULL &&
        rhs->kind == VELO_AST_CALL && expr_is_none_typed(rhs)) {
        /* a None-typed call into a pointer optional: run it, then NULL */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_native_expr(cg, mod, rhs));
        cx_push(cg, seq, cx_text(cg, ", NULL)"));
        return seq;
    }
    return lower_native_expr_to(cg, mod, rhs, target);
}

/* Lower @p rhs for a slot of ctype @p target, wrapping a struct into a {tag,
 * obj} velo_cgproto when the target is the tagged-pointer representation
 * (protocol / any / sum). Shared by call arguments and LET/`=` assignments so a
 * variant struct flows into a sum/any slot identically everywhere. */
cx_node_t *
lower_native_expr_to(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                     cg_ctype_t target)
{
    if (target == CT_OPTIONAL) {
        return lower_optional_wrap(cg, mod, rhs, NULL);
    }
    /* `rhs != NULL` explicitly: this function tolerates a NULL rhs (an absent
     * optional child), which the ctype_of below is deliberately NULL-safe for —
     * so a new check that dereferences rhs has to carry its own guard. */
    if (ct_is_cgproto(target) && rhs != NULL && rhs->kind == VELO_AST_NONE) {
        /* A None into a sum / protocol slot. It cannot lower to the bare NULL a
         * None struct pointer uses: this slot is a velo_cgproto VALUE, so `=
         * NULL` is a C type error. This function is the one coercion point
         * for every site reaching this seam, so the fix is a single branch.
         * The callers are a
         * LET/assign, a `return`, a struct-literal field, a call argument, a
         * spawn argument, an await/select result, and a by-reference channel
         * send — everything that lands a value in a typed slot.
         *
         * The representation is {tag = VELO_CGPROTO_NONE_TAG, obj = NULL}, and
         * BOTH halves earn their place:
         *   - obj == NULL is the None TEST, already the convention
         *     velo_cgproto_copy uses ("a None value copies to itself"). The tag
         *     cannot serve as the test because struct_index starts at 0, so a
         *     zero tag is a real struct. THE TAG IS NEVER THE TEST — a None
         *     STRUCT widened into a sum keeps its variant's real tag with a
         *     NULL obj, so only obj identifies a None in general.
         *   - the tag is -1, which struct_index never returns for a real
         *     struct. That single choice buys the two consumers for free: a
         *     match arm compares `tag == <index>` against an index >= 0, so a
         *     None matches NO struct pattern and falls to the wildcard arm; and
         *     the protocol method dispatch switches on the tag, so a None lands
         *     on its `default:` arm, which faults. Both are exactly what the VM
         *     oracle does (a None sum falls through every case; a method call
         * on None is a runtime error). */
        return cx_text(cg, "(velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL}");
    }
    if (none_call_fills_slot(rhs, target)) {
        /* a call to a None-returning task used as a VALUE (`return
         * noop(n)` in a `-> Circle` task, `c: Circle = noop(n)`). Legal: its
         * static type is None and a struct / sum / protocol slot is nullable
         * (docs/lang/README.md), so the VM runs the call and stores None. Its
         * C spelling is a `void` call, which no slot can take: run it for its
         * effect and yield the slot's None — `(call, <the None this target
         * spells>)`, the None coming from the arm above / the NONE literal's
         * own lowering so the two can never disagree. CALLS only: any other
         * None-typed value (a None-typed local) would be `(x, NULL)`, an
         * unused-value error, so it keeps its old path. */
        static const velo_ast_node_t none_lit = {.kind = VELO_AST_NONE};
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_native_expr(cg, mod, rhs));
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, lower_native_expr_to(cg, mod, &none_lit, target));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    const velo_ast_node_t *wide = cg_struct_widens_to_cgproto(target, rhs);
    if (wide != NULL) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_textf(cg, "(velo_cgproto){%d, ", struct_index(cg, wide)));
        cx_push(cg, seq, lower_native_expr(cg, mod, rhs));
        cx_push(cg, seq, cx_text(cg, "}"));
        return seq;
    }
    return lower_native_expr(cg, mod, rhs);
}

/* Is @p n (a BINARY or UNARY node) a constant int subtree whose `+ - *` or
 * unary `-` WRAPS? Then its folded value goes in @p out.
 *
 * Printed as written, such a subtree is a C constant expression with a signed
 * overflow, which -Werror=overflow rejects (the generated C did not compile:
 * `9223372036854775807 + 1`, `0x8000000000000000 * -1`, `0 -
 * 0x8000000000000000`, `-0x8000000000000000 - 1`, `-(-0x8000000000000000)`).
 * The language WRAPS (constants wrap at fold time), and
 * THE constant fold (velo_ast_fold_int) wraps through the int_ops.h helpers
 * the VM runs, so its value is the VM's runtime answer. Only a WRAPPING
 * subtree is replaced: every other constant keeps its emitted bytes.
 *
 * Read by the BINARY and the UNARY arm of lower_native_expr (both may head
 * such a subtree; the outermost one wins, the inner ones are never reached).
 * `-0x8000000000000000` itself is the one-node case of the
 * UNARY arm. Re-folding at every node is O(depth) per node, accepted: a fold
 * stops at the first runtime leaf. */
bool
cg_fold_wrapped_int(const velo_ast_node_t *n, int64_t *out)
{
    velo_ast_fold_ctx_t fc = {0};
    if (velo_ast_fold_int(n, &fc, out) != VELO_AST_FOLD_OK) {
        return false;
    }
    /* `-0x8000000000000000` itself: the fold calls a `-` on a literal its
     * spelling, not a wrap (so `-0x8000000000000000 + 1` keeps its bytes),
     * but `(-INT64_MIN)` as written is the C overflow. */
    return fc.wrapped || (n->kind == VELO_AST_UNARY &&
                          n->a->kind == VELO_AST_INT && *out == INT64_MIN);
}

/* The comma operands a flat chain groups by: C's comma is left-associative,
 * and a C compiler may recurse on a comma chain as deep as it is long (gcc
 * 15 overflows its 8 MB stack at 100,000 operands), so the operands are
 * nested in parenthesised groups of this many, about log_64 N deep. */
#define CG_CHAIN_COMMA_GROUP 64

/* @p items[0..n) (comma operands, in order) as `(i0, i1, ...)`, grouped
 * CG_CHAIN_COMMA_GROUP at a time; @p items is reused as scratch. */
static cx_node_t *
cg_comma_grouped(cg_t *cg, cx_node_t **items, size_t n)
{
    while (n > CG_CHAIN_COMMA_GROUP) {
        size_t m = 0;
        for (size_t i = 0; i < n; i += CG_CHAIN_COMMA_GROUP) {
            size_t end =
                i + CG_CHAIN_COMMA_GROUP < n ? i + CG_CHAIN_COMMA_GROUP : n;
            cx_node_t *grp = cx_seq(cg);
            cx_push(cg, grp, cx_text(cg, "("));
            for (size_t k = i; k < end; k++) {
                if (k > i) {
                    cx_push(cg, grp, cx_text(cg, ", "));
                }
                cx_push(cg, grp, items[k]);
            }
            cx_push(cg, grp, cx_text(cg, ")"));
            items[m++] = grp;
        }
        n = m;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    for (size_t k = 0; k < n; k++) {
        if (k > 0) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, items[k]);
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* A LONG OPERATOR CHAIN LOWERS FLAT: `(t = (<s[k-1]>), t = (<s[k-2]>), ...,
 * t)`, each spine node lowered with the one below it read from the temp (the
 * chain seam), so this emitter nests no level a term, and the comma operands
 * are grouped (cg_comma_grouped) so the C compiler does not either. The
 * container of an `in` on the spine is assigned first (the VM's order). A temp
 * is reused while the spine's C type stays the same. Evaluation order is the
 * recursion's: each left operand before its right. */
static cx_node_t *
lower_native_chain_flat(cg_t *cg, uint16_t mod, const velo_ast_node_t *top)
{
    if (!cg->arg_seq_active) {
        cg_fail(cg, top, VELO_CG_UNSUPPORTED,
                "a long operator chain outside a statement");
        return cx_text(cg, "");
    }
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(top, &spine, &ns)) {
        cg_fail(cg, top, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return cx_text(cg, "");
    }
    /* The fold cg_fold_wrapped_int asks of each spine node, in one pass. The
     * topmost spine node that folds is printed as its value when it wraps
     * (what the BINARY arm does) or is an int or a bool, so a constant run
     * costs no temp a term; the nodes above it never fold. */
    int64_t folded = 0;
    bool wrapped = false;
    size_t from = velo_ast_fold_spine_prefix(spine, ns, &folded, &wrapped);
    cx_node_t *lit = NULL;
    if (from < ns) {
        cg_ctype_t fct = ctype_of(spine[from]);
        lit = wrapped || fct == CT_INT ? cx_int64_literal(cg, folded)
              : fct == CT_BOOL         ? cx_text(cg, folded ? "true" : "false")
                                       : NULL;
    }
    if (from == 0 && lit != NULL) {
        free((void *)spine);
        return lit;
    }
    size_t folds_from = lit != NULL ? ns : from;
    if (lit == NULL) {
        from = ns;
    }
    size_t lowered = from < ns ? from + 1 : ns; /* spine[0..lowered) */
    size_t nin = 0;
    for (size_t i = 0; i < lowered; i++) {
        nin += spine[i]->op == VELO_TOK_KW_IN &&
               !cg_arg_is_const_literal(spine[i]->b);
    }
    /* one comma operand an `in` container and a spine node, plus the final
     * read */
    size_t cap = nin + ns + 1;
    cx_node_t **items = (cx_node_t **)malloc(cap * sizeof *items);
    const velo_ast_node_t **pre_nodes = (const velo_ast_node_t **)malloc(
        (nin > 0 ? nin : 1) * sizeof *pre_nodes);
    const char **pre_names =
        (const char **)malloc((nin > 0 ? nin : 1) * sizeof *pre_names);
    if (items == NULL || pre_nodes == NULL || pre_names == NULL) {
        free((void *)items);
        free((void *)pre_nodes);
        free((void *)pre_names);
        free((void *)spine);
        cg_fail(cg, top, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return cx_text(cg, "");
    }
    size_t nitems = 0;
    const velo_ast_node_t *saved_node = cg->chain_subst_node;
    const char *saved_name = cg->chain_subst_name;
    bool saved_folds = cg->chain_subst_folds;
    const velo_ast_node_t **saved_pre_nodes = cg->chain_pre_nodes;
    const char **saved_pre_names = cg->chain_pre_names;
    size_t saved_npre = cg->n_chain_pre;
    cg->chain_subst_node = NULL;
    /* An `in` evaluates its container before its key, so a container runs
     * before everything below its node on the spine: top-down, first. */
    size_t npre = 0;
    for (size_t i = 0; i < lowered && npre < nin && !cg->failed; i++) {
        const velo_ast_node_t *c = spine[i]->b;
        if (spine[i]->op != VELO_TOK_KW_IN || cg_arg_is_const_literal(c)) {
            continue;
        }
        cx_node_t *cv = lower_native_expr(cg, mod, c);
        const char *cn =
            cg_arg_temp_new(cg, ctype_of(c), expr_struct(c), c->rtype);
        if (cn == NULL) {
            break;
        }
        cx_node_t *asg = cx_seq(cg);
        cx_push(cg, asg, cx_text(cg, cn));
        cx_push(cg, asg, cx_text(cg, " = ("));
        cx_push(cg, asg, cv);
        cx_push(cg, asg, cx_text(cg, ")"));
        items[nitems++] = asg;
        pre_nodes[npre] = c;
        pre_names[npre++] = cn;
    }
    cg->chain_pre_nodes = pre_nodes;
    cg->chain_pre_names = pre_names;
    cg->n_chain_pre = npre;
    const char *tn = NULL;
    const velo_ast_node_t *prev = NULL;
    for (size_t i = lowered; i-- > 0 && !cg->failed;) {
        const velo_ast_node_t *s = spine[i];
        cg->chain_subst_folds = i >= folds_from;
        cx_node_t *v = i == from ? lit : lower_native_expr(cg, mod, s);
        if (tn == NULL || ctype_of(s) != ctype_of(prev) ||
            expr_struct(s) != expr_struct(prev) ||
            !velo_lang_type_eq(s->rtype, prev->rtype)) {
            tn = cg_arg_temp_new(cg, ctype_of(s), expr_struct(s), s->rtype);
            if (tn == NULL) {
                break;
            }
        }
        cx_node_t *asg = cx_seq(cg);
        cx_push(cg, asg, cx_text(cg, tn));
        cx_push(cg, asg, cx_text(cg, " = ("));
        cx_push(cg, asg, v);
        cx_push(cg, asg, cx_text(cg, ")"));
        items[nitems++] = asg;
        cg->chain_subst_node = s;
        cg->chain_subst_name = tn;
        prev = s;
    }
    cg->chain_subst_node = saved_node;
    cg->chain_subst_name = saved_name;
    cg->chain_subst_folds = saved_folds;
    cg->chain_pre_nodes = saved_pre_nodes;
    cg->chain_pre_names = saved_pre_names;
    cg->n_chain_pre = saved_npre;
    free((void *)pre_nodes);
    free((void *)pre_names);
    free((void *)spine);
    if (nitems < cap) {
        items[nitems++] = cx_text(cg, tn != NULL ? tn : "0");
    }
    cx_node_t *seq = cg_comma_grouped(cg, items, nitems);
    free((void *)items);
    return seq;
}

static cx_node_t *
lower_expr_tryprop(cg_t *cg, const velo_ast_node_t *n)
{
    /* a NESTED `!` lowers only through its statement's hoist
     * (lower_native_stmt, stmt_nested_tryprop); a ROOT one is lowered by
     * its statement arm and never reaches here. Anything else is a
     * gate/emitter drift — fail loudly. */
    if (n == cg->tryprop_subst_node && cg->tryprop_subst_name != NULL) {
        return cx_text(cg, cg->tryprop_subst_name);
    }
    cg_fail(cg, n, VELO_CG_UNSUPPORTED,
            "a `!` outside an admitted position reached the emitter");
    return cx_text(cg, "");
}

static cx_node_t *
lower_expr_await(cg_t *cg, const velo_ast_node_t *n)
{
    /* An await in EXPRESSION position lowers only through the
     * substitution seam: the async walker has already parked on every
     * future and read each value into its own transient, and these are
     * the nodes it recorded (emit_async_await_expr_stmt). Any other
     * await reaching here is a gate/emitter drift — fail loudly rather
     * than emit a wait that cannot exist mid-expression. */
    for (int si = 0; si < cg->n_await_subst; si++) {
        if (cg->await_subst_nodes[si] == n &&
            cg->await_subst_names[si] != NULL) {
            return cx_text(cg, cg->await_subst_names[si]);
        }
    }
    cg_fail(cg, n, VELO_CG_UNSUPPORTED,
            "an await outside an admitted position reached the emitter");
    return cx_text(cg, "");
}

static cx_node_t *
lower_expr_comprehension(cg_t *cg, const velo_ast_node_t *n)
{
    /* a comprehension in EXPRESSION position lowers only
     * through the hoist substitution seam (hoist_comprehension_stmt,
     * above lower_native_loop_open) — building one needs a full loop,
     * not one C expression, so the `for`-iterable and bare-`return`
     * gate arms that admit it (native_stmt_ok) rely on their own
     * emitters having hoisted it into a temp FIRST. Any other
     * comprehension reaching here (nested inside a larger expression) is
     * a gate/emitter drift — the gate never admits that shape — so fail
     * loudly rather than silently mis-lowering. */
    if (cg->comp_hoist_node == n) {
        return cx_text(cg, cg->comp_hoist_name);
    }
    for (int i = cg->n_comp_subst; i-- > 0;) {
        if (cg->comp_subst_nodes[i] == n) {
            return cx_text(cg, cg->comp_subst_names[i]);
        }
    }
    cg_fail(cg, n, VELO_CG_UNSUPPORTED,
            "a comprehension outside an admitted position reached the "
            "emitter");
    return cx_text(cg, "");
}

static cx_node_t *
lower_expr_int(cg_t *cg, const velo_ast_node_t *n)
{
    int64_t v = 0;
    /* BACKSTOP: the checker rejects an out-of-range decimal
     * literal at compile time, so this is unreachable for a checked
     * program; kept as a loud decline rather than deleted. */
    if (!velo_lang_parse_int_literal(n->text, n->text_len, &v)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED, "bad integer literal");
        return cx_text(cg, "");
    }
    return cx_int64_literal(cg, v);
}

static cx_node_t *
lower_expr_char(cg_t *cg, const velo_ast_node_t *n)
{
    /* A char literal is its code point as an int64 constant; rtype char
     * makes str()/print/compare treat it as a char. The parser validated
     * the one-code-point rule. */
    int64_t cp = 0;
    if (!velo_lang_parse_char_literal(n->text, n->text_len, &cp)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED, "bad char literal");
        return cx_text(cg, "");
    }
    return cx_int64_literal(cg, cp);
}

static cx_node_t *
lower_expr_duration(cg_t *cg, const velo_ast_node_t *n)
{
    /* A duration literal ([0-9]+(ms|us|ns|s)) is a whole-ms int constant —
     * sub-ms units round up, via the shared
     * velo_lang_parse_duration_ms (the VM compiler calls it too). */
    int64_t ms = 0;
    if (!velo_lang_parse_duration_ms(n->text, n->text_len, &ms)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED, "invalid duration literal");
        return cx_text(cg, "");
    }
    return cx_int64_literal(cg, ms);
}

static cx_node_t *
lower_expr_float(cg_t *cg, const velo_ast_node_t *n)
{
    /* The lexeme is plain strtod syntax, so it is valid C double source —
     * including an exponent (`1e-10`), which the lexer folds into the
     * literal rather than leaving for the parser.
     *
     * An OVERFLOWING constant (`1e999`) never gets here: the checker
     * rejects it (C11 6.4.4.2p4 leaves it undefined). An
     * underflowing one (`1e-400`) is legal and the VM's strtod rounds it
     * to 0.0 / a denormal; a literal that rounds to ZERO is spelled
     * `0.0` here, because the C compiler warns "floating constant
     * truncated to zero" (-Werror=overflow) on the source form. */
    double fv = 0.0;
    if (velo_lang_parse_float_literal(n->text, n->text_len, &fv) && fv == 0.0) {
        return cx_text(cg,
                       n->text_len > 0 && n->text[0] == '-' ? "(-0.0)" : "0.0");
    }
    if (n->text_len > 0 && n->text[0] == '-') {
        /* A macro-built signed text: parenthesised, so a
         * unary minus on it is not the C decrement `--2.5`. */
        cx_node_t *neg = cx_seq(cg);
        cx_push(cg, neg, cx_text(cg, "("));
        cx_push(cg, neg, cx_text_n(cg, n->text, n->text_len));
        cx_push(cg, neg, cx_text(cg, ")"));
        return neg;
    }
    return cx_text_n(cg, n->text, n->text_len);
}

/* One distinct literal too long for a C string literal: its decoded bytes,
 * in cx_arena. */
struct cg_long_lit {
    const unsigned char *bytes;
    size_t len;
    struct cg_long_lit *next;
};

/* The index of @p bytes in the unit's long-literal table, added when new
 * (a literal lowered twice, or two equal ones, share one array); UINT32_MAX
 * after a latched failure. */
static uint32_t
long_lit_index(cg_t *cg, const velo_ast_node_t *at, const char *bytes,
               size_t blen)
{
    if (!cg->long_lit_declared) {
        /* The scan that latches native_has_long_lits saw no such literal,
         * or the literal lowers ahead of the declaration. */
        cg_fail(cg, at, VELO_CG_UNSUPPORTED,
                "a string literal longer than 4095 bytes here");
        return UINT32_MAX;
    }
    uint32_t k = 0;
    for (const struct cg_long_lit *l = cg->long_lits; l != NULL;
         l = l->next, k++) {
        if (l->len == blen && memcmp(l->bytes, bytes, blen) == 0) {
            return k;
        }
    }
    struct cg_long_lit *l = velo_arena_alloc(&cg->cx_arena, sizeof *l);
    unsigned char *copy = velo_arena_alloc(&cg->cx_arena, blen);
    if (l == NULL || copy == NULL) {
        cg_fail(cg, at, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return UINT32_MAX;
    }
    memcpy(copy, bytes, blen);
    *l = (struct cg_long_lit){.bytes = copy, .len = blen};
    if (cg->long_lits_tail != NULL) {
        cg->long_lits_tail->next = l;
    } else {
        cg->long_lits = l;
    }
    cg->long_lits_tail = l;
    return cg->n_long_lits++;
}

/* @ref cg_str_lit (codegen_expr_internal.h). */
cx_node_t *
cg_str_lit(cg_t *cg, const velo_ast_node_t *at, const char *bytes, size_t blen)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cgstr_lit(velo__arena, "));
    if (blen <= VELO_CG_STR_LIT_MAX) {
        cx_push(cg, seq, cx_copy_n(cg, CX_CSTR, bytes, (uint32_t)blen));
    } else {
        uint32_t k = long_lit_index(cg, at, bytes, blen);
        if (k == UINT32_MAX) {
            return seq; /* latched */
        }
        cx_push(cg, seq, cx_textf(cg, "velo__long_lit(%uu)", k));
    }
    cx_push(cg, seq, cx_textf(cg, ", %zu)", blen));
    return seq;
}

/* @ref emit_long_lit_decl (codegen_expr_internal.h). */
void
emit_long_lit_decl(cg_t *cg)
{
    if (cg->failed || !cg->native_has_long_lits) {
        return;
    }
    fputs("/* A string literal longer than C11 guarantees, as a static byte\n"
          " * array: defined after the bodies (velo__long_lit). */\n"
          "static const char *velo__long_lit(uint32_t velo__k);\n",
          cg->out);
    cg->long_lit_declared = true;
}

/* @ref emit_long_lit_table (codegen_expr_internal.h). */
void
emit_long_lit_table(cg_t *cg)
{
    if (cg->failed || !cg->long_lit_declared) {
        return;
    }
    /* `static inline` when no site calls it: an unused definition is then
     * no -Wunused-function warning. */
    fprintf(cg->out, "\n%sconst char *\nvelo__long_lit(uint32_t velo__k)\n{\n",
            cg->n_long_lits == 0 ? "static inline " : "static ");
    if (cg->n_long_lits == 0) {
        fputs("    (void)velo__k;\n    return \"\";\n}\n", cg->out);
        return;
    }
    uint32_t k = 0;
    for (const struct cg_long_lit *l = cg->long_lits; l != NULL;
         l = l->next, k++) {
        fprintf(cg->out, "    static const unsigned char velo__ll%u[%zu] = {",
                k, l->len + 1);
        for (size_t i = 0; i < l->len; i++) {
            fprintf(cg->out, "%s0x%02x,", i % 12 == 0 ? "\n        " : " ",
                    l->bytes[i]);
        }
        fputs("\n        0x00};\n", cg->out);
    }
    fputs("    static const unsigned char *const velo__ll[] = {", cg->out);
    for (k = 0; k < cg->n_long_lits; k++) {
        fprintf(cg->out, "%svelo__ll%u", k > 0 ? ", " : "", k);
    }
    fputs("};\n    return (const char *)velo__ll[velo__k];\n}\n", cg->out);
}

static cx_node_t *
lower_expr_string(cg_t *cg, const velo_ast_node_t *n)
{
    /* Decode the domain escapes AT CODEGEN (the same shared unescape eval
     * uses, so the bytes agree), then emit the decoded bytes as a C string
     * literal wrapped in an arena string. `velo_cgstr_lit` points at the
     * static C literal (strings are immutable), so no copy. The decoded
     * bytes are arena-copied by cg_str_lit BEFORE the free. */
    char *bytes = NULL;
    size_t blen = 0;
    if (!velo_lang_string_unescape(n->text, n->text_len, &bytes, &blen)) {
        cg_fail(cg, n, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return cx_text(cg, "");
    }
    cx_node_t *lit = cg_str_lit(cg, n, bytes, blen);
    free(bytes);
    return lit;
}

static cx_node_t *
lower_expr_bytes(cg_t *cg, const velo_ast_node_t *n)
{
    /* A bytes literal lowers through the SAME path as a
     * str's: the shared bytes decoder (velo_lang_bytes_unescape, the one
     * the VM's compiler and the parser run) yields the exact bytes, and
     * emit_c_string spells every one of 0x00..0xFF unambiguously (3-digit
     * octal), so an embedded NUL rides the (bytes, len) pair into
     * velo_cgstr_lit exactly as it does on the VM. The parser already
     * validated the body, so a decode failure here is OOM. */
    char *bytes = NULL;
    size_t blen = 0;
    const char *why = NULL;
    if (!velo_lang_bytes_unescape(n->text, n->text_len, &bytes, &blen, &why)) {
        cg_fail(cg, n, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return cx_text(cg, "");
    }
    cx_node_t *lit = cg_str_lit(cg, n, bytes, blen);
    free(bytes);
    return lit;
}

static cx_node_t *
lower_expr_ident(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* A bare task name in a value position becomes a closure over the
     * task's thunk (no captures); any other identifier is a plain variable.
     *
     * ident_value_task_decl (not find_task_by_name): a LOCAL
     * closure shadowing a same-named task must not be routed through
     * find_task_by_name's bare name match, which would emit a
     * closure literal over the TASK's thunk symbol (register_closures_
     * walk, resolving the same name through the same predicate, never
     * minted that thunk in the first place — an undeclared-identifier
     * native compile error, `tools/parity.sh` exit 4, not merely a
     * decline) instead of reading the local variable this call site
     * actually names. */
    const velo_ast_node_t *vt = ident_value_task_decl(cg, mod, n);
    if (vt != NULL) {
        return cx_delegate2(cg, cx_emit_task_closure, mod, vt, NULL, n->rtype,
                            0, NULL);
    }
    /* A SYNC body's path-current allocation, or -- inside a FRAME (an
     * async task's run_fn, a lazy generator's step fn) --
     * the member THIS occurrence's own checker-stamped type
     * lives in: the checker's flow typing already resolved which
     * binding a read sees, so no flow-sensitive walk is needed here,
     * only a per-occurrence lookup (struct cg_frame_idents). A read of a
     * `T | None` the checker proved present reads its payload: a by-value
     * payload's member, a pointer payload's pointer itself. */
    if (velo_ast_read_unwraps(n) &&
        !velo_lang_type_rides_null_niche(tsubst_resolve(n->rtype))) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cg_alloc_use_ident(cg, n));
        cx_push(cg, seq, cx_text(cg, ".velo__value"));
        return seq;
    }
    return cg_alloc_use_ident(cg, n);
}

static cx_node_t *
lower_expr_lambda(cg_t *cg, const velo_ast_node_t *n)
{
    /* Build the closure value: velo_cglambda_<i>_make(arena, <captures…>),
     * capturing the enclosing locals by name (materialised into the env).
     */
    int li = lambda_index(cg, n);
    /* The captures are the plan's (capture_plan.h): the gate admitted
     * this lambda through the same set, so it is never NULL here. */
    const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, n);
    uint32_t nc = cs != NULL ? cs->count : 0;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "velo_cglambda_%d_make(velo__arena", li));
    for (uint32_t c = 0; c < nc; c++) {
        const char *cn = cs->caps[c].name;
        uint32_t cl = cs->caps[c].name_len;
        cx_push(cg, seq, cx_text(cg, ", "));
        /* The CAPTURE SITE reads the enclosing function's current
         * allocation -- inside a FRAME, the member the capture plan's
         * stamped type lives in; the helper's own
         * re-materialized locals stay plain-named (a fresh scope). */
        struct local_ident want = cg_type_identity(cs->caps[c].type);
        cx_push(cg, seq, cg_alloc_use_typed(cg, cn, cl, &want));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* A plain read: a name, or a struct field / enum member read off one. With
 * no call anywhere in its chain, reading it twice gives the value reading it
 * once does. (A struct-keyed set or dict `in` runs a user dunder with no CALL
 * node, but such a container is never a plain read's neighbour: a link that
 * reads it again would compare the container, which the checker refuses.) */
static bool
chain_operand_plain(const velo_ast_node_t *e)
{
    switch (e->kind) {
    case VELO_AST_IDENT:
        return true;
    case VELO_AST_ATTR:
        return (e->aux >= 0 || e->aux == VELO_AST_ATTR_ENUM_MEMBER) &&
               e->a != NULL && chain_operand_plain(e->a);
    default:
        return velo_ast_chain_operand_cloned(e);
    }
}

/* Are two plain reads (chain_operand_plain) the same spelling? Then a link
 * re-reading both would be a C self-comparison (`a == a`), which
 * -Wtautological-compare rejects; their temps are two variables. */
static bool
chain_operands_same(const velo_ast_node_t *x, const velo_ast_node_t *y)
{
    if (x->kind != y->kind || x->text_len != y->text_len ||
        (x->text_len > 0 && memcmp(x->text, y->text, x->text_len) != 0)) {
        return false;
    }
    if (x->kind == VELO_AST_ATTR) {
        return chain_operands_same(x->a, y->a);
    }
    return x->kind == VELO_AST_IDENT;
}

/* `a < b == c` (VELO_AST_CHAIN) -> `((L0) && (L1))`, each link Li lowered
 * with its VELO_AST_CHAIN_REF leaves bound by the comparison-chain seam.
 * When every referenced operand is a plain read, no link calls anything and
 * no link compares a read with the same read, a reference is the operand
 * lowered again (nothing can run between the two reads). Otherwise every
 * referenced operand is assigned to a temp, in source order, just before the
 * first link that reads it:
 * `((t0 = a, t1 = b, (L0)) && (t2 = c, (L1)))` -- C's `&&` short-circuits
 * as the VM's jumps do, and a comma sequences. */
static cx_node_t *
lower_expr_chain(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    size_t ncmp = (size_t)n->aux;
    uint32_t refs = velo_ast_chain_refs(n);
    bool reread = true;
    for (size_t k = 0; k <= ncmp && reread; k++) {
        reread = !((refs >> k) & 1U) || chain_operand_plain(n->items.items[k]);
    }
    for (size_t i = 0; i < ncmp && reread; i++) {
        reread = !node_has_call(n->items.items[ncmp + 1 + i]) &&
                 !chain_operands_same(n->items.items[i], n->items.items[i + 1]);
    }
    /* A range tail's last link compares x with hi too, two apart. */
    reread = reread && !(n->op == VELO_TOK_KW_IN &&
                         chain_operands_same(n->items.items[ncmp - 2],
                                             n->items.items[ncmp]));
    if (!reread && !cg->arg_seq_active) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a comparison chain outside a statement");
        return cx_text(cg, "");
    }
    const char *names[VELO_AST_CHAIN_MAX + 1] = {0};
    const velo_ast_node_t *saved_chain = cg->cmp_chain;
    const char *const *saved_names = cg->cmp_chain_names;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    for (size_t i = 0; i < ncmp && !cg->failed; i++) {
        if (i > 0) {
            cx_push(cg, seq, cx_text(cg, " && "));
        }
        cx_push(cg, seq, cx_text(cg, "("));
        for (size_t k = i == 0 ? 0 : i + 1; k <= i + 1 && !reread; k++) {
            if (!((refs >> k) & 1U)) {
                continue;
            }
            const velo_ast_node_t *e = n->items.items[k];
            cx_node_t *v = lower_native_expr(cg, mod, e);
            names[k] =
                cg_arg_temp_new(cg, ctype_of(e), expr_struct(e), e->rtype);
            if (names[k] == NULL) {
                break;
            }
            cx_push(cg, seq, cx_textf(cg, "%s = (", names[k]));
            cx_push(cg, seq, v);
            cx_push(cg, seq, cx_text(cg, "), "));
        }
        cg->cmp_chain = n;
        cg->cmp_chain_names = reread ? NULL : names;
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq,
                lower_native_expr(cg, mod, n->items.items[ncmp + 1 + i]));
        cx_push(cg, seq, cx_text(cg, "))"));
        cg->cmp_chain = saved_chain;
        cg->cmp_chain_names = saved_names;
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* A VELO_AST_CHAIN_REF inside the link lower_expr_chain is lowering. */
static cx_node_t *
lower_expr_chain_ref(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *chain = cg->cmp_chain;
    if (chain == NULL || n->aux < 0 || (size_t)n->aux > (size_t)chain->aux) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a chain operand read outside its chain");
        return cx_text(cg, "");
    }
    if (cg->cmp_chain_names == NULL) {
        /* The plain-read form: the operand again, outside the seam (its
         * own subtree holds no reference to this chain). */
        cg->cmp_chain = NULL;
        cx_node_t *v = lower_native_expr(cg, mod, chain->items.items[n->aux]);
        cg->cmp_chain = chain;
        return v;
    }
    const char *name = cg->cmp_chain_names[n->aux];
    if (name == NULL) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a chain operand read before its evaluation");
        return cx_text(cg, "");
    }
    return cx_text(cg, name);
}

static cx_node_t *
lower_expr_unary(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* `not` negates a BOOL (bool-only since the truthiness removal);
     * `~`/`-` act on the value. */
    cx_node_t *seq = cx_seq(cg);
    if (n->op == VELO_TOK_KW_NOT) {
        cx_push(cg, seq, cx_text(cg, "(!"));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (n->op == VELO_TOK_TILDE && ctype_of(n->a) == CT_ENUM) {
        /* `~f` on a `@flags` enum: the BOUNDED complement `mask & ~f`
         * (mask = OR of every member value, velo_ast_enum_mask — the one
         * definition the VM emits from too), so the result never carries
         * bits outside the enum's universe. */
        const velo_ast_node_t *ed =
            n->a->rtype != NULL ? n->a->rtype->sdecl : NULL;
        cx_push(cg, seq,
                cx_textf(cg, "(%lld & ~", (long long)velo_ast_enum_mask(ed)));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    /* A wrapping constant `-` (`-0x8000000000000000`, ;
     * `-(-0x8000000000000000)`) prints its folded value. */
    int64_t wrap_v = 0;
    if (n->op == VELO_TOK_MINUS && cg_fold_wrapped_int(n, &wrap_v)) {
        return cx_int64_literal(cg, wrap_v);
    }
    if (n->op == VELO_TOK_TILDE && ctype_of(n->a) == CT_BOOL &&
        n->a->kind != VELO_AST_BOOL) {
        /* `~` on a RUNTIME bool: the VM converts it to an
         * int first (B2I, then BITNOT: `~True` is -2), while C's `~` on a
         * non-constant `bool` is -Werror=bool-operation. Spelled as
         * `x ^ -1` (the same value in two's complement) because gcc's
         * check looks THROUGH an `(int64_t)` cast when the operand is a
         * comparison or `!` (`~(int64_t)(i == 3)` still warns). A bool
         * LITERAL keeps `(~true)`: under C11 `true` is an int constant,
         * so there is no warning, the answer is already the VM's and its
         * emitted bytes are unchanged. Every other `~` keeps its raw
         * operator. */
        cx_push(cg, seq, cx_text(cg, "(((int64_t)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
        cx_push(cg, seq, cx_text(cg, ")) ^ -1)"));
        return seq;
    }
    if (cg_unary_int_wraps(n)) {
        /* a runtime int `-x` is velo_lang_ineg (the VM's
         * NEG_INT): `-INT64_MIN` wraps to itself, defined. */
        cx_push(cg, seq, cx_text(cg, "velo_lang_ineg("));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    cx_push(cg, seq,
            cx_text(cg, n->op == VELO_TOK_TILDE  ? "(~"
                        : n->op == VELO_TOK_PLUS ? "(+"
                                                 : "(-"));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

static cx_node_t *
lower_expr_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* `X if C else Y` -> C's `?:`, whose short-circuit
     * semantics already match the language's (only the taken arm is
     * evaluated) — the same reasoning the `and`/`or` arm gives for
     * `&&`/`||`. Each arm lowers INTO this expression's ctype through
     * lower_native_expr_to, the typed-slot seam: an arm of the same
     * ctype (or an int widened under a float conditional, which C's `?:`
     * converts) is lowered as itself, a struct arm of a sum-typed
     * conditional is wrapped {tag, obj}, a None / None-typed-call arm
     * spells the slot's None (the gate, cond_arm_ctype_ok,
     * admits exactly these). A by-reference arm (str/struct/list) is
     * just as fine under `?:` as under `&&`/`||`'s bool arms are — each
     * side is already an arena-owned value/pointer, not a temporary this
     * expression must build. */
    cg_ctype_t ct = ctype_of(n);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, " ? "));
    cx_push(cg, seq, lower_native_expr_to_t(cg, mod, n->b, ct, n->rtype));
    cx_push(cg, seq, cx_text(cg, " : "));
    cx_push(cg, seq, lower_native_expr_to_t(cg, mod, n->c, ct, n->rtype));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

static cx_node_t *
lower_expr_attr(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* A module-function value `m.f` used as a first-class value -> a
     * closure over the module task's (module-qualified) thunk. The same
     * shape as the bare task-as-value IDENT; the decl carries its mod_id,
     * so the thunk name qualifies, and the gate already proved its
     * signature native (task_value_native). */
    const velo_ast_node_t *mvt = module_value_task_decl(cg, mod, n);
    if (mvt != NULL) {
        return cx_delegate2(cg, cx_emit_task_closure, mod, mvt, NULL, n->rtype,
                            0, NULL);
    }
    /* An enum member `Color.RED` -> the C enum constant velo_user_Color_RED
     * (the base names the enum, the attribute the member).
     *
     * Through the enum's DECLARATION, never through `n->a`: the base is an
     * IDENT at the USE site, so its mod_id is the module DOING THE READING.
     * Handing that to the name helper asks the reader which module
     * qualifies the enum, and the reader always answers "mine" — emitting
     * `velo_user_Color_GREEN` against a definition spelled
     * `velo_user_colors___Color_GREEN`. */
    if (n->aux == VELO_AST_ATTR_ENUM_MEMBER) {
        const velo_ast_node_t *edecl = enum_member_edecl(cg, mod, n);
        if (edecl == NULL) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED, "unknown enum");
            return cx_text(cg, "");
        }
        return cx_member_cname(cg, cg->user_prefix, mod, edecl, n->text,
                               n->text_len);
    }
    /* Reflection `<taskname>.__flags__ / __name__ / __doc__` -> a compile-
     * time constant read from the named task's AST (the same values the
     * other backends fold), so all three agree. */
    if (n->aux == VELO_AST_REFLECT_FLAGS || n->aux == VELO_AST_REFLECT_NAME ||
        n->aux == VELO_AST_REFLECT_DESCRIPTION) {
        /* n->a->resolved_decl (stamped alongside the aux tag
         * at the ONE site this resolves, typecheck.c's reflection arm)
         * first — the same "read the checker's stamp, don't re-derive
         * it by name" rule callee_task_decl/ident_value_task_decl
         * document. Falls back to find_task_by_name only
         * when the recording check never ran (unreached in production,
         * same as those two). */
        const velo_ast_node_t *task =
            n->a->resolved_decl != NULL
                ? n->a->resolved_decl
                : find_task_by_name(cg, mod, n->a->text, n->a->text_len);
        if (task == NULL) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED, "unknown task in reflection");
            return cx_text(cg, "");
        }
        if (n->aux == VELO_AST_REFLECT_FLAGS) {
            return cx_textf(cg, "%d", (int)task->task_flags);
        }
        const char *bytes = task->text;
        uint32_t blen = task->text_len;
        char *desc = NULL;
        size_t dlen = 0;
        if (n->aux == VELO_AST_REFLECT_DESCRIPTION) {
            if (!velo_lang_doc_description(task->doc, task->doc_len, &desc,
                                           &dlen)) {
                cg_fail(cg, n, VELO_CG_UNSUPPORTED, "out of memory");
                return cx_text(cg, "");
            }
            bytes = desc;
            blen = (uint32_t)dlen;
        }
        cx_node_t *lit = cg_str_lit(cg, n, bytes, blen);
        free(desc);
        return lit;
    }
    /* `recv.field` -> a NULL-checked read (a struct reference is nullable,
     * and a field of None is a runtime error, matching eval). */
    const velo_ast_node_t *sdecl = expr_struct(n->a);
    if (sdecl == NULL || n->aux < 0 || (size_t)n->aux >= sdecl->items.count) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "unresolved field access in the native backend");
        return cx_text(cg, "");
    }
    const velo_ast_node_t *field = sdecl->items.items[n->aux];
    if (sdecl->flag) {
        /* An `@extern` VIEW read: the base is a bare C pointer, so the
         * velo-struct member forms below would deref the wrong shape.
         * The per-field accessor (emit_extern_handle_pins) NULL-checks,
         * faults, and converts — and single-evaluates the base as its
         * argument, so call and non-call receivers take one form. */
        bool vstr =
            cg_extern_view_field_kind(sdecl, (size_t)n->aux) == VELO_EXTERN_STR;
        cx_node_t *vq = cx_seq(cg);
        cx_push(cg, vq,
                cx_member_cname(cg, "velo_cgview_", sdecl->mod_id, sdecl,
                                field->text, field->text_len));
        cx_push(cg, vq, cx_text(cg, vstr ? "(velo__arena, " : "("));
        cx_push(cg, vq, lower_native_expr(cg, mod, n->a));
        cx_push(cg, vq, cx_text(cg, ", velo__err)"));
        return vq;
    }
    if (node_has_call(n->a)) {
        /* A receiver that CANNOT be re-evaluated (a call result). Structs
         * are by-pointer, so single-evaluate it through velo_cgnullchk:
         * passed by value it is computed once. On None it faults and
         * returns the caller's FAULT struct (a compound literal below,
         * emit_struct_fault_init); reading a field of it yields exactly
         * what emit_native_zero gives on the re-usable path below — a
         * container field its `velo_cg_oom_*` singleton, never NULL,
         * everything else its zero. The struct C name
         * comes from emit_struct_cname (NOT bare emit_user_name), so a
         * generic instance carries its `___G___` suffix — else a
         * multiply-instantiated generic returned by the call would name an
         * undefined struct. */
        const struct velo_lang_type *rinst = tsubst_resolve(n->a->rtype);
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "((struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, rinst,
                             0, NULL));
        cx_push(cg, seq, cx_text(cg, " *)velo_cgnullchk("));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
        cx_push(cg, seq, cx_text(cg, ", velo__err, &(struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, rinst,
                             0, NULL));
        cx_push(cg, seq, cx_text(cg, ")"));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_fault_init, mod, sdecl, NULL,
                             rinst, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "))->"));
        cx_push(cg, seq, cx_ident(cg, field->text, field->text_len));
        return seq;
    }
    /* A re-usable receiver: lowering it twice — the condition and the
     * true-branch — is harmless: a deterministic value and a first-wins
     * fault (e.g. a bounds-checked `pts[0]`). A read of a `T | None` field
     * the checker proved present reads its payload: the record's member
     * for a by-value payload, the pointer itself for a pointer one. */
    const struct velo_lang_type *vt = n->rtype;
    const bool member = velo_ast_read_unwraps(n) &&
                        !velo_lang_type_rides_null_niche(tsubst_resolve(vt));
    if (member) {
        /* the field's record type; the zero below renders after this
         * returns, so it lives in the cx arena */
        struct velo_lang_type *opt =
            velo_arena_alloc(&cg->cx_arena, sizeof *opt);
        if (opt == NULL) {
            cg_fail(cg, n, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return cx_text(cg, "");
        }
        memset(opt, 0, sizeof *opt);
        opt->kind = VELO_LT_OPTIONAL;
        opt->elem = tsubst_resolve(vt);
        vt = opt;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, member ? "((" : "("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, " != NULL ? ("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, ")->"));
    cx_push(cg, seq, cx_ident(cg, field->text, field->text_len));
    cx_push(cg, seq,
            cx_text(cg, " : (velo_cgfault_kind(velo__err, "
                        "VELO_LANG_FAULT_NONE_FIELD_GET), "));
    /* The typed zero uses the ACCESS node's resolved type, not the field's
     * declared annotation — so a generic field (value: T) read on a
     * concrete instance (Box[Point]) zeroes as the concrete type, not the
     * unresolved `T`. For a non-generic field the two agree. The decl is
     * the NOMINAL one (struct or enum): an enum-typed field zeroes as
     * `(enum velo_user_Color)0`, and struct-only expr_struct would hand
     * the CT_ENUM arm a NULL to dereference. */
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_zero, mod, nominal_decl(vt), NULL,
                         vt, member ? (int)ctype_of_type(vt) : (int)ctype_of(n),
                         NULL));
    cx_push(cg, seq, cx_text(cg, member ? "))).velo__value" : "))"));
    return seq;
}

/* Lower expression @p n to a C-expression tree. Always returns
 * a node — after a cg_fail it is an empty snippet the caller may still hang
 * in a tree, since a failed program's output is discarded.
 *
 * An int the checker widened to float (widen_float, the mark the VM's I2F
 * reads) is cast explicitly: C converts it at the float slot anyway, but MSVC's
 * /W4 (C4244) reports every implicit int64-to-double conversion, and a
 * variadic or _Generic reader would not convert at all. */
cx_node_t *
lower_native_expr(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n == NULL || !n->widen_float || ctype_of(n) != CT_INT) {
        return lower_native_expr_unwidened(cg, mod, n);
    }
    cx_node_t *w = cx_seq(cg);
    cx_push(cg, w, cx_text(cg, "(double)("));
    cx_push(cg, w, lower_native_expr_unwidened(cg, mod, n));
    cx_push(cg, w, cx_text(cg, ")"));
    return w;
}

/* @ref lower_native_expr_unwidened (codegen_expr_internal.h). */
cx_node_t *
lower_native_expr_unwidened(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* a hoisted parking call (an `if` condition / `return` value)
     * whose result the async walker has already read into a temp. */
    if (n == cg->call_subst_node && cg->call_subst_name != NULL) {
        return cx_text(cg, cg->call_subst_name);
    }
    const char *chain_temp = cg_chain_temp_of(cg, n);
    if (chain_temp != NULL) {
        return cx_text(cg, chain_temp);
    }
    if (n->kind == VELO_AST_CALL && cg_comp_of(n, NULL) != NULL) {
        /* A multi-`for` comprehension: built like a plain one (its arm). */
        return lower_expr_comprehension(cg, n);
    }
    if (velo_ast_is_chain(n) && n->a != cg->chain_subst_node &&
        velo_ast_spine_longer_than(n, CG_CHAIN_FLAT_MIN)) {
        return lower_native_chain_flat(cg, mod, n);
    }
    switch (n->kind) {
    case VELO_AST_TRYPROP:
        return lower_expr_tryprop(cg, n);
    case VELO_AST_AWAIT:
        return lower_expr_await(cg, n);
    case VELO_AST_COMPREHENSION:
        return lower_expr_comprehension(cg, n);
    case VELO_AST_INT:
        return lower_expr_int(cg, n);
    case VELO_AST_CHAR:
        return lower_expr_char(cg, n);
    case VELO_AST_DURATION:
        return lower_expr_duration(cg, n);
    case VELO_AST_FLOAT:
        return lower_expr_float(cg, n);
    case VELO_AST_BOOL:
        return cx_text(cg, n->flag ? "true" : "false");
    case VELO_AST_NONE:
        /* A None in a native program only reaches a struct slot -> NULL. */
        return cx_text(cg, "NULL");
    case VELO_AST_STRING:
        return lower_expr_string(cg, n);
    case VELO_AST_BYTES:
        return lower_expr_bytes(cg, n);
    case VELO_AST_IDENT:
        return lower_expr_ident(cg, mod, n);
    case VELO_AST_LAMBDA:
        return lower_expr_lambda(cg, n);
    case VELO_AST_CHAIN:
        return lower_expr_chain(cg, mod, n);
    case VELO_AST_CHAIN_REF:
        return lower_expr_chain_ref(cg, mod, n);
    case VELO_AST_BINARY:
        return lower_expr_binary(cg, mod, n);
    case VELO_AST_UNARY:
        return lower_expr_unary(cg, mod, n);
    case VELO_AST_COND:
        return lower_expr_cond(cg, mod, n);
    case VELO_AST_ATTR:
        return lower_expr_attr(cg, mod, n);
    case VELO_AST_TUPLE:
    case VELO_AST_LIST:
        return lower_expr_sequence_literal(cg, mod, n);
    case VELO_AST_SET:
        return lower_expr_set_literal(cg, mod, n);
    case VELO_AST_DICT:
        return lower_expr_dict_literal(cg, mod, n);
    case VELO_AST_INDEX:
        return lower_expr_index(cg, mod, n);
    case VELO_AST_SLICE:
        return lower_expr_slice(cg, mod, n);
    case VELO_AST_CALL:
        return lower_expr_call(cg, mod, n);
    default:
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "expression not supported by the native backend");
        return cx_text(cg, "");
    }
}
