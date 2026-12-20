/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_expr_ops.c
 * @brief Equality, enum flags, operator dunders and binary operators.
 *
 * Equality comparability, enum flags and match totality, the boolean-condition
 * rule, operator DUNDER dispatch and its hints, tensor arithmetic and the
 * binary operators. Called from check_expr_impl (typecheck_expr.c). See
 * typecheck.c's own top-of-file doc for the two-pass checker this file is a
 * satellite of.
 */

#include <stdbool.h>
#include <stdint.h> /* uint16_t: a module id */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/meta.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPER */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_bulk_internal.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/typecheck_stmt_internal.h"

/* The equality-comparability class of a type: numbers (int/float/bool/enum)
 * compare by value, strings by value, references (struct/protocol/sum/None) by
 * identity. Anything else — a list/dict/set/tuple/range, a file/socket/channel/
 * function/future — has NO defined equality (the C backend fail-to-emits such a
 * ==, and the VM's generic path is degenerate). 0 = not comparable. */
int
eq_class(type_t t)
{
    if (t.kind == TY_INT || t.kind == TY_FLOAT || t.kind == TY_BOOL ||
        t.kind == TY_ENUM) {
        return 1; /* number */
    }
    if (t.kind == TY_STRING) {
        return 2; /* string */
    }
    if (t.kind == TY_STRUCT || t.kind == TY_PROTOCOL || t.kind == TY_SUM ||
        t.kind == TY_NONE) {
        return 3; /* reference (identity; None is the null case) */
    }
    if (t.kind == TY_CHAR) {
        return 4; /* char — distinct: `char == char`, never `char == int` */
    }
    if (t.kind == TY_BYTES) {
        return 5; /* bytes — distinct from str: `b"x" == "x"` is a type error
                   * (docs/bytes-design.md §3: str and bytes never mix) */
    }
    return 0;
}

/* Whether `l == r` / `l != r` is defined: both operands in the same
 * comparability class. TY_ANY / TY_VAR (an unchecked value or a generic body's
 * type parameter) are permissive — a specialization resolves the real type.
 *
 * An ENUM compares ONLY to the SAME enum — never to a different enum, and never
 * to a plain number. Its ordinal is an implementation detail (`int(e)` is the
 * sanctioned way to read it), so `Color.RED == 0` is rejected; write
 * `int(Color.RED) == 0`. And two STRUCTS or two SUMS must be the SAME nominal
 * type. Without these, a CROSS-enum / enum-vs-number / CROSS-struct / CROSS-sum
 * `==` type-checks — and cross-enum silently compares by ORDINAL (`Color.RED ==
 * Size.BIG` is true because both are member 0), enum-vs-number leaks the
 * ordinal, cross-struct / cross-sum are always identity-false. Each is a type
 * confusion the backends only ever boxed; rejecting keeps the two backends in
 * lockstep (both reject) and surfaces the bug. Cross-KIND reference pairs stay
 * comparable — `struct == None`, `struct == its member sum` are not
 * two-of-a-kind confusions. */
static bool
eq_comparable(type_t l, type_t r)
{
    if (l.kind == TY_ANY || l.kind == TY_VAR || r.kind == TY_ANY ||
        r.kind == TY_VAR) {
        return true;
    }
    int lc = eq_class(l);
    if (lc == 0 || lc != eq_class(r)) {
        return false;
    }
    if (l.kind == TY_ENUM || r.kind == TY_ENUM) {
        return l.kind == TY_ENUM && r.kind == TY_ENUM && type_same(&l, &r);
    }
    if (l.kind == TY_STRUCT && r.kind == TY_STRUCT && !type_same(&l, &r)) {
        return false;
    }
    if (l.kind == TY_SUM && r.kind == TY_SUM && !type_same(&l, &r)) {
        return false;
    }
    return true;
}

/* The payloads a `T | None` container element or tuple position compares
 * by: a scalar (both backends' optional `==` helpers) or a str / bytes (the
 * NULL-safe velo_cgstr_opt_eq). Read by value_eq_ok and the `in` rule. */
static bool
opt_elem_eq_ok(type_t payload)
{
    switch (payload.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_ENUM:
    case TY_CHAR:
    case TY_STRING:
    case TY_BYTES:
        return true;
    default:
        return false;
    }
}

/* A value type whose `==` is a structural compare the backends can carry: a
 * scalar (numbers/enum/str), or a container of such — recursively, so
 * `List[List[int]]` and `Dict[str, Set[int]]` are fine. A struct/func/channel
 * element is NOT (a struct would need its own `__eq__` threaded through, a
 * later slice), so a container holding one declines here. */
static bool
value_eq_ok(type_t t)
{
    switch (t.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_ENUM:
    case TY_CHAR: /* a code point compares as its int value */
    case TY_STRING:
    case TY_BYTES: /* byte-wise, the same EQ as a str's */
        return true;
    case TY_LIST:
    case TY_SET:
        return t.elem != NULL && value_eq_ok(*t.elem);
    case TY_TUPLE: {
        /* Per position (a heterogeneous tuple compares when EVERY position's
         * type does; the VM's EQ_VALUE walks a per-position equality
         * descriptor, compiler.c's eq_desc_of). */
        if (t.elems == NULL) {
            return t.elem != NULL && value_eq_ok(*t.elem);
        }
        for (uint32_t i = 0; i < t.nelems; i++) {
            if (t.elems[i] == NULL || !value_eq_ok(*t.elems[i])) {
                return false;
            }
        }
        return true;
    }
    case TY_DICT:
        return t.key != NULL && t.elem != NULL && value_eq_ok(*t.key) &&
               value_eq_ok(*t.elem);
    case TY_OPTIONAL:
        /* `T | None` of a scalar or str/bytes: None equals only None. A
         * container payload has no `==` against a value (tc_optional_eq). */
        return t.elem != NULL && opt_elem_eq_ok(*t.elem);
    default:
        return false;
    }
}

/* Does container type @p t hold a `T | None` at any depth? */
static bool
eq_holds_optional(type_t t)
{
    switch (t.kind) {
    case TY_OPTIONAL:
        return true;
    case TY_LIST:
    case TY_SET:
    case TY_DICT:
        return (t.elem != NULL && eq_holds_optional(*t.elem)) ||
               (t.key != NULL && eq_holds_optional(*t.key));
    case TY_TUPLE:
        if (t.elems == NULL) {
            return t.elem != NULL && eq_holds_optional(*t.elem);
        }
        for (uint32_t i = 0; i < t.nelems; i++) {
            if (t.elems[i] != NULL && eq_holds_optional(*t.elems[i])) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

/* `t == (1, None)`: a literal right operand of `==` / `!=` takes the left's
 * container type when that type holds an optional, which the literal alone
 * could not infer (a literal of the same container kind only; on the left a
 * literal keeps its own type). */
static bool
eq_literal_takes_left(velo_token_kind_t op, type_t l, const velo_ast_node_t *b)
{
    bool same_kind = (b->kind == VELO_AST_LIST && l.kind == TY_LIST) ||
                     (b->kind == VELO_AST_TUPLE && l.kind == TY_TUPLE) ||
                     (b->kind == VELO_AST_SET && l.kind == TY_SET) ||
                     (b->kind == VELO_AST_DICT && l.kind == TY_DICT);
    return (op == VELO_TOK_EQ || op == VELO_TOK_NE) && same_kind &&
           value_eq_ok(l) && eq_holds_optional(l);
}

/* Two containers compare structurally (`==`/`!=`) when they are the SAME
 * container type and every element/key/value type is value_eq_ok. */
static bool
container_eq_ok(type_t l, type_t r)
{
    bool container = l.kind == TY_LIST || l.kind == TY_SET ||
                     l.kind == TY_DICT || l.kind == TY_TUPLE;
    return container && type_same(&l, &r) && value_eq_ok(l);
}

/* (The deferred op-check machinery that lived here — record a var-bearing
 * operator, re-validate it per instantiation in a post-pass — is GONE, made
 * dead by front-end monomorphization: no generic body is checked in the real
 * pass any more (a task's only quietly, a struct method's not at all), so
 * nothing could ever record. Every operator is checked CONCRETELY, in the
 * clone, by the ordinary constraints below.) */

/* Is @p edecl decorated `@flags`? Quiet: a malformed attribute list answers
 * false here and is REPORTED by the decorator pass at the back — the same
 * split as the str() rewrite's @derive[name] query. */
bool
enum_is_flags(const velo_ast_node_t *edecl)
{
    uint32_t mask = 0;
    return velo_lang_meta_enum_derives(edecl, &mask, NULL) == VELO_SUCCESS &&
           (mask & VELO_LANG_META_ENUM_FLAGS) != 0;
}

/* Both operands of a binary op are the SAME `@flags` enum — the shape the
 * bitwise ops and `in` membership operate on. */
bool
both_flags_enums(type_t l, type_t r)
{
    return l.kind == TY_ENUM && r.kind == TY_ENUM && l.sdecl != NULL &&
           l.sdecl == r.sdecl && enum_is_flags(l.sdecl);
}

bool
enum_ordered_pair(type_t l, type_t r)
{
    return l.kind == TY_ENUM && r.kind == TY_ENUM && l.sdecl != NULL &&
           l.sdecl == r.sdecl && !enum_is_flags(l.sdecl);
}

/* Resolve a literal-pattern ATTR @p lit's ENUM DECL — which enum `Enum.MEMBER`
 * / `mod.Enum.MEMBER` names — mirroring check_expr's dotted-enum-member
 * resolution order exactly, but READ-ONLY: sym_find / module_lookup /
 * enum_lookup / module_member_enum only, none of which mutate @p tc. NULL
 * when @p lit is not a dotted enum-member literal at all (a bare int/str
 * literal, or an ordinary attribute access on a local value).
 *
 * Deliberately NOT keyed on the VELO_AST_ATTR_ENUM_MEMBER tag check_expr
 * writes onto this very node — that write fires ONLY while
 * velo_lang_typecheck_types is recording types (see its doc comment), so an
 * enum-totality rule built on it would make a plain velo_lang_typecheck run
 * (no types recorded — e.g. a VM-only compile) disagree with a
 * types-recording run about which matches are total: the cross-backend
 * divergence class this project treats as its costliest defect. Re-deriving
 * the same answer from the raw AST both ways agree, always. */
static const velo_ast_node_t *
resolve_attr_enum_decl(tc_t *tc, const velo_ast_node_t *lit)
{
    if (lit == NULL || lit->kind != VELO_AST_ATTR || lit->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *base = lit->a;
    if (base->kind == VELO_AST_IDENT) {
        /* `Color.RED`: base must be an enum's own name, not a local (whose
         * `.field` would be an ordinary attribute access) or a module (whose
         * `.member` is a const/task, handled at a shallower ATTR — a module
         * enum member is the DEEPER form below). */
        if (tc_module_base(tc, base) >= 0 ||
            sym_find(tc, base->text, base->text_len) != NULL) {
            return NULL;
        }
        return enum_lookup(tc, base->text, base->text_len);
    }
    if (base->kind == VELO_AST_ATTR) {
        /* `mod.Color.RED`: base is itself `mod.Color`. */
        int emod = tc_module_base(tc, base->a);
        if (emod < 0) {
            return NULL;
        }
        return module_member_enum(tc, emod, base->text, base->text_len);
    }
    return NULL;
}

/* Does pattern @p pat — a plain member literal, or (the or-pattern form)
 * one alternative of a `p0 | p1 | …` whose alternatives are all literals —
 * name enum member @p mem of enum @p edecl? Used only to test COVERAGE, for
 * the enum-match totality rule below and the tuple one
 * (tc_tuple_match_is_total): a guard is read by the caller, never
 * here (an or-pattern's own alternatives cannot carry one — parser.c — so
 * recursing into one needs no guard check of its own). */
bool
tc_pattern_names_member(tc_t *tc, const velo_ast_node_t *edecl,
                        const velo_ast_node_t *pat, const velo_ast_node_t *mem)
{
    if (pat == NULL) {
        return false;
    }
    if ((velo_ast_pat_kind_t)pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            if (tc_pattern_names_member(tc, edecl, pat->items.items[i], mem)) {
                return true;
            }
        }
        return false;
    }
    if ((velo_ast_pat_kind_t)pat->aux != VELO_AST_PAT_LITERAL) {
        return false; /* wildcard/capture/struct/sequence/mapping: no member */
    }
    const velo_ast_node_t *lit = pat->a;
    return lit != NULL && resolve_attr_enum_decl(tc, lit) == edecl &&
           lit->text_len == mem->text_len &&
           memcmp(lit->text, mem->text, mem->text_len) == 0;
}

/* THE ENUM-MATCH TOTALITY RULE (L4). Is match @p m's arm set TOTAL over its
 * NON-@flags enum subject @p edecl — does some UNGUARDED arm's plain member
 * pattern name every one of @p edecl's members (the union across arms,
 * counting an or-pattern's alternatives)?
 *
 * SOUND WHERE THE STRUCT/SUM/PROTOCOL CASE IS NOT (see match_terminates'
 * doc): `assignable` admits None into a struct/sum/protocol slot, so a
 * complete variant dispatch there still falls through on a None subject. An
 * enum slot REFUSES None outright — kind_assignable falls through to
 * `from == to`, and TY_NONE != TY_ENUM — so there is no None-shaped hole left
 * once every member has an unconditional arm. @flags stays excluded by the
 * caller: a combination value (`RED | GREEN`) matches no single member, so
 * even an all-members match over a `@flags` enum still needs the wildcard.
 *
 * A guarded arm (`case Color.RED if cond:`) does not cover — a guard can be
 * false at runtime, the same reason match_terminates itself never credits a
 * guarded wildcard/capture arm with totality. */
bool
enum_match_is_total(tc_t *tc, const velo_ast_node_t *edecl,
                    const velo_ast_node_t *m)
{
    for (size_t mi = 0; mi < edecl->items.count; mi++) {
        const velo_ast_node_t *mem = edecl->items.items[mi];
        bool covered = false;
        for (size_t ai = 0; ai < m->items.count && !covered; ai++) {
            const velo_ast_node_t *arm = m->items.items[ai];
            if (arm == NULL || arm->kind != VELO_AST_MATCH_CASE ||
                arm->b != NULL) {
                continue;
            }
            covered = tc_pattern_names_member(tc, edecl, arm->a, mem);
        }
        if (!covered) {
            return false;
        }
    }
    return true;
}

/* THE condition rule: a condition (if/while/comprehension filter/match
 * guard) and every and/or/not operand is a BOOL — truthiness is gone (explicit
 * predicates fit the language; the old per-type truthiness cost every
 * condition-taking form a two-backend rule and silently boxed whole tasks).
 * TY_ANY passes — a poisoned operand already reported itself. The error
 * suggests the predicate the value wants. */
void
require_bool_cond(tc_t *tc, type_t t, const velo_ast_node_t *at,
                  const char *what)
{
    if (tc->failed || t.kind == TY_BOOL || t.kind == TY_ANY) {
        return;
    }
    const char *hint;
    switch (t.kind) {
    case TY_LIST:
    case TY_SET:
    case TY_DICT:
    case TY_TUPLE:
    case TY_RANGE:
    case TY_CHAN:
        hint = "len(x) > 0";
        break;
    case TY_STRING:
        hint = "x != \"\"";
        break;
    case TY_BYTES:
        hint = "len(x) > 0";
        break;
    case TY_STRUCT:
    case TY_SUM:
    case TY_PROTOCOL:
        hint = "x != None";
        break;
    case TY_OPTIONAL:
        hint =
            at != NULL && at->kind == VELO_AST_IDENT ? NULL : "x is not None";
        break;
    case TY_INT:
    case TY_FLOAT:
        hint = "x != 0";
        break;
    case TY_CHAR:
        /* A char compares only against a char — `x != 0` would be a second
         * error on top of this one — so name the code point. */
        hint = "int(x) != 0";
        break;
    default:
        hint = "a comparison";
        break;
    }
    if (hint == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s must be a bool, got %s — write an explicit predicate "
                "(e.g. %.*s is not None); the language has no truthiness",
                what, tn(t), (int)at->text_len, at->text);
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "%s must be a bool, got %s — write an explicit predicate "
            "(e.g. %s); the language has no truthiness",
            what, tn(t), hint);
}

/* The arithmetic dunder an operator dispatches to, or NULL if it has none.
 * `//` and `**` joined in DG2 (they reach the same default arm as + - *,
 * so each was one row); `%` joined in DG4 — it shares a switch case with
 * the bitwise ops and never reaches the default arm, so its dispatch is
 * an explicit call in that case, the same one-copy shape `/` uses. */
static const char *
arith_dunder_of(velo_token_kind_t op)
{
    return dunder_of_binop(op);
}

/* Does @p decl carry an `@extern`? Defined with the rest of the `@extern`
 * checking; `@sizeof` needs it to refuse a struct whose layout is a C
 * header's. */

/* True if @p sdecl is an `@extern` struct — a plain C record, a view onto one,
 * or a body-less handle. The distinguishing property for every caller: its
 * layout belongs to a C header, so THE LANGUAGE FORBIDS METHODS ON IT.
 *
 * A NAMED PREDICATE because the `flag || has_extern_attr` pair had four inline
 * copies (the @sizeof refusal, the storage-model reader, the crossing test, and
 * now the two diagnostic hints). `flag` alone is not enough — it marks only the
 * transparent form — which is why every copy spells the disjunction. */
bool
struct_is_extern(const velo_ast_node_t *sdecl)
{
    return sdecl != NULL && (sdecl->flag || has_extern_attr(sdecl));
}

/* The parenthesised phrase naming the dunder an author could DEFINE to make
 * @p op work on left operand @p l, or "" when naming one would mislead. Writes
 * into @p buf; the RETURN is what the caller prints with a single `%s`, so the
 * wording exists once even though three failure arms show it.
 *
 * THREE ways it would mislead, each a live shape and each measured:
 *   1. the operator has no dunder at all — the bitwise set `& | ^ << >>` shares
 *      a switch case with `%`, and the census calls those unproposed;
 *   2. the left operand is not a struct — there is no reflected `__radd__` BY
 *      DESIGN, so `2 * vec` cannot be fixed by defining anything on Vec2, and
 *      a SUM or PROTOCOL left operand is silent for the same reason (defining
 *      the dunder on a variant does not make the sum dispatch);
 *   3. the left operand is an `@extern` struct, which CANNOT HAVE METHODS at
 *      all — the hint would name a method the language refuses to accept.
 *
 * Safe against "define the method you already wrote" by construction, not by
 * checking twice: a failure arm is reached only after try_arith_dunder
 * DECLINED, and it declines only when method_lookup finds nothing. A struct
 * that defines the dunder with a bad signature returns TRUE and fails inside
 * build_dunder_call with its own, better message.
 *
 * A NAMED PREDICATE because THREE failure arms read it — the arithmetic
 * default (`+ - * // **`), `/`, and `%` — the same three try_arith_dunder
 * itself is called from. They must agree about when a hint is honest. */
static const char *
arith_dunder_hint(velo_token_kind_t op, type_t l, char *buf, size_t cap)
{
    const char *dunder = arith_dunder_of(op);
    if (dunder == NULL || l.kind != TY_STRUCT || l.sdecl == NULL ||
        struct_is_extern(l.sdecl)) {
        return "";
    }
    snprintf(buf, cap, " (or a left operand defining %s)", dunder);
    return buf;
}

/* The index-assignment member of the dunder-hint family: the phrase naming
 * what would make `obj[i] = v` work on target type @p xs, or "" when naming
 * anything would mislead. Same honesty rule as its siblings (struct only, and
 * never an `@extern` struct, whose layout is a C header's so methods are
 * forbidden).
 *
 * TWO distinct messages, because two distinct things are wrong. A struct with
 * no `__setitem__` wants to define one. A struct that HAS one, used with an
 * augmented `[op]=`, does not: `obj[i] += v` would have to compose
 * `__getitem__` and `__setitem__`, which DN3 deliberately did not decide, so
 * telling that author to "define __setitem__" would send them to write a
 * method they already have. That second case is the whole reason this takes
 * @p op. */
const char *
setitem_dunder_hint(type_t xs, velo_token_kind_t op, char *buf, size_t cap)
{
    if (xs.kind != TY_STRUCT || xs.sdecl == NULL ||
        struct_is_extern(xs.sdecl)) {
        return "";
    }
    if (method_lookup(xs.sdecl, "__setitem__", 11) != NULL) {
        if (op != VELO_TOK_ASSIGN) {
            snprintf(buf, cap,
                     " (its __setitem__ backs plain `=` only, not an "
                     "augmented assignment)");
            return buf;
        }
        return ""; /* plain `=` with a __setitem__ never reaches this arm */
    }
    snprintf(buf, cap, " (or a struct defining __setitem__)");
    return buf;
}

/* The unary twin of arith_dunder_hint: the phrase naming the dunder that would
 * make `-x` work on operand @p v, or "" when naming one would mislead.
 *
 * Shares the SAME honesty rule as its binary sibling and for the same reasons —
 * a non-struct operand cannot be helped by defining anything, and an `@extern`
 * struct's layout belongs to a C header so the language FORBIDS methods on it.
 * The wording differs (there is no "left" operand in a unary position), which
 * is why this is a sibling rather than a call into the binary one.
 *
 * Reached only after try_neg_dunder declined, and that declines only when
 * method_lookup finds nothing — so it cannot tell an author to write a method
 * they already wrote. */
const char *
unary_neg_dunder_hint(type_t v, char *buf, size_t cap)
{
    if (v.kind != TY_STRUCT || v.sdecl == NULL || struct_is_extern(v.sdecl)) {
        return "";
    }
    snprintf(buf, cap, " (or a struct defining __neg__)");
    return buf;
}

/* Dispatch unary `-` over a struct operand: `-x` -> `x.__neg__()` (DN3, the
 * FIRST unary dunder position). Returns false when @p v is not a struct or
 * defines no `__neg__`, leaving the caller's numeric refusal to fire.
 *
 * Zero arguments, which is why build_dunder_call takes an arg LIST — the
 * receiver is the UNARY node's own operand (node->a), not an argument.
 *
 * Unary `~` deliberately gets NO dunder: it is integer-only in meaning (the
 * bitwise family has none, per the dunder census), and `not` is boolean-only.
 * Only `-` is an arithmetic operator with a struct-meaningful negation.
 *
 * Under `quiet` the REWRITE is skipped and the dunder's declared return type is
 * returned instead, so an unannotated `y = -x` still infers — the same contract
 * try_arith_dunder and the __getitem__ rewrite keep, and the reason the
 * provisional pass must not mutate the tree. */
bool
try_neg_dunder(tc_t *tc, velo_ast_node_t *node, type_t v, type_t *out)
{
    if (v.kind != TY_STRUCT || v.sdecl == NULL) {
        return false;
    }
    const velo_ast_node_t *m = method_lookup(v.sdecl, "__neg__", 7);
    if (m == NULL) {
        return false;
    }
    if (tc->quiet) {
        if (m->a == NULL) {
            *out = scalar(TY_ANY);
            return true;
        }
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = v.sdecl->c;
        *out = ty_from_annotation(tc, m->a);
        tc->tparam_scope = saved;
        tc_callrec_dunder(tc, node, v, m, node->a, NULL, *out);
        return true;
    }
    velo_ast_node_t *recv = node->a;
    node->a = NULL;
    *out = build_dunder_call(tc, node, recv, NULL, 0, "__neg__", 7, &v, NULL);
    return true;
}

/* Dispatch a binary operator over a LEFT struct operand to @p dunder, if the
 * struct defines it: `a + b` -> `a.__add__(b)`, `a / b` -> `a.__truediv__(b)`
 * (the dunder protocol, `/` included). Returns false when there
 * is no such method, leaving @p node untouched for the numeric path.
 *
 * ONE COPY, called from two arms. `/` cannot share the arithmetic arm — true
 * division has its own case because its result is always float — so without
 * this the dispatch would exist twice, and the two copies would drift exactly
 * as the reflected-operand and quiet-pass rules evolve. There is no reflected
 * form (`__radd__`) by design: only a left struct operand dispatches.
 *
 * Under `quiet` the REWRITE is skipped and the dunder's declared return type is
 * returned instead, so an unannotated `c = a + b` still infers (like
 * __getitem__); the provisional pass must not mutate the tree. The rewrite
 * lowers to a method CALL, so no backend ever sees a dunder. */
static bool
try_arith_dunder(tc_t *tc, const velo_ast_node_t *node, const char *dunder,
                 type_t l, const type_t *rt, type_t *out)
{
    if (dunder == NULL) {
        /* Uniform across the THREE call sites (default arm, `/`, `%`):
         * dropping an arith_dunder_of row must degrade to "no dispatch",
         * not strlen(NULL) — review-verified SIGSEGV without this. */
        return false;
    }
    size_t dlen = strlen(dunder);
    const velo_ast_node_t *m = method_lookup(l.sdecl, dunder, dlen);
    if (m == NULL) {
        return false;
    }
    if (tc->quiet) {
        /* TY_ANY only for an unannotated dunder; otherwise its declared return,
         * resolved in the struct's type-param scope. */
        if (m->a == NULL) {
            *out = scalar(TY_ANY);
            return true;
        }
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = l.sdecl->c;
        *out = ty_from_annotation(tc, m->a);
        tc->tparam_scope = saved;
        tc_callrec_dunder(tc, node, l, m, node->a, node->b, *out);
        return true;
    }
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    velo_ast_node_t *recv = n->a;
    velo_ast_node_t *arg = n->b;
    n->a = NULL;
    n->b = NULL;
    velo_ast_node_t *dargs[1] = {arg};
    *out = build_dunder_call(tc, n, recv, dargs, 1, dunder, dlen, &l, rt);
    return true;
}

/* Is `/` defined for @p t's storage format? FLOAT DTYPES ONLY (DEC-T-DIV-2),
 * and the refusal is the conservative half of two facts the language already
 * holds: velo's `/` is TRUE division, whose result is always a `float`
 * (check_binary's own `/` arm returns TY_FLOAT for two ints), and tensor
 * arithmetic does not PROMOTE a storage format (docs/tensor-design.md's T5
 * records dtype promotion as deliberately refused). An `I32 / I32` would
 * therefore have to either promote to a float tensor or silently mean FLOOR
 * division — one operator with two meanings, which is the thing the language
 * spends its static typing to avoid. A program that wants the quotient of two
 * integer tensors converts them to a float dtype and gets one answer.
 *
 * ONE COPY, read by both the tensor-tensor arm and the tensor-scalar one. */
static bool
tensor_div_dtype_ok(tc_t *tc, const velo_ast_node_t *node, type_t t)
{
    if (velo_dtype_class(t.dtype) == VELO_DTYPE_CLASS_FLOAT) {
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            "'/' is not defined for %s: true division always produces a float "
            "and tensor arithmetic does not promote a storage format (use a "
            "float dtype)",
            tn(t));
    return false;
}

/* `**` ON A TENSOR IS FLOAT-ONLY (libm `pow` per element) and the TENSOR IS
 * THE BASE: `t ** s` and `t ** u` are defined, `s ** t` is not (it would be
 * one more operand order with no use the program cannot write with `exp`).
 * An integer power is the scalar helper's checked business (a negative
 * exponent faults), which no integer-tensor kernel mirrors. ONE copy, read
 * by the tensor-tensor and tensor-scalar arms. */
static bool
tensor_pow_ok(tc_t *tc, const velo_ast_node_t *node, type_t l, type_t r)
{
    if (l.kind != TY_ARRAY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'**' takes the tensor as its base: a number raised to %s is "
                "not defined",
                tn(r));
        return false;
    }
    if (velo_dtype_class(l.dtype) != VELO_DTYPE_CLASS_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'**' is defined for float tensors only, got %s", tn(l));
        return false;
    }
    return true;
}

/* TENSOR-SCALAR BROADCAST (classifier slice C3) — `t * lr`,
 * `lr * t`, `1.0 - t`, `t / n`. Reached from check_tensor_binary when exactly
 * one operand is a tensor; the operator set has already been narrowed to
 * `+ - * /` there.
 *
 * THE RESULT IS THE TENSOR'S TYPE, dynamic extents and all — a scalar has no
 * shape to disagree about, so there is no agreement rule here at all and the
 * dynamic half of the per-axis rule rides along untouched.
 *
 * THE CLASS MUST MATCH, and that is the only thing this arm refuses beyond a
 * non-number: an `int` scalar against a float tensor converts exactly (it is
 * what `t[i] = 1` already does), but a `float` scalar against an INTEGER tensor
 * would have to truncate to be storable, which is a silent narrowing the
 * language does not do anywhere else. Refused rather than rounded.
 *
 * A `bool` SCALAR IS AN INT — `is_number`'s Python bool-is-int
 * rule, unlike everywhere else in this function, was not being honoured here:
 * `t + True` failed with the same message as `t + "x"`. It joins the int arm
 * below, never the float one — a bool's numeric value is always 0/1, so it can
 * never trip the float-into-an-integer-tensor truncation refusal. Both
 * backends still have to convert the payload out of its bool bit before the
 * broadcast kernel touches it (compile_binary's B2I / the native `(int64_t)`
 * cast already applied to every scalar operand there).
 */
static type_t
check_tensor_scalar(tc_t *tc, const velo_ast_node_t *node, velo_token_kind_t op,
                    type_t l, type_t r)
{
    type_t t = l.kind == TY_ARRAY ? l : r;
    type_t sc = l.kind == TY_ARRAY ? r : l;
    if (sc.kind == TY_ANY) {
        /* An operand whose type never resolved; the error that produced it is
         * already reported, so answering the tensor's type keeps this
         * statement from adding a second, derived one. */
        return t;
    }
    if (sc.kind != TY_INT && sc.kind != TY_FLOAT && sc.kind != TY_BOOL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "elementwise arithmetic needs a tensor or a number on both "
                "sides, got %s and %s",
                tn(l), tn(r));
        return scalar(TY_ANY);
    }
    if (op == VELO_TOK_SLASH && !tensor_div_dtype_ok(tc, node, t)) {
        return scalar(TY_ANY);
    }
    if (op == VELO_TOK_STARSTAR && !tensor_pow_ok(tc, node, l, r)) {
        return scalar(TY_ANY);
    }
    if (velo_dtype_class(t.dtype) != VELO_DTYPE_CLASS_FLOAT &&
        sc.kind == TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "elementwise arithmetic on %s needs an int, got %s (a float "
                "scalar would have to be truncated to be stored)",
                tn(t), tn(sc));
        return scalar(TY_ANY);
    }
    return t;
}

/* ELEMENTWISE TENSOR ARITHMETIC — `a + b`, `a - b`, `a * b` on
 * two `Array`/`Tensor` operands of the SAME type, producing a NEW tensor.
 *
 * A BUILTIN ARM IN `check_binary`, not a dunder. The dunder protocol is keyed
 * on `TY_STRUCT` + an `sdecl` whose body holds method declarations
 * (`try_arith_dunder` → `method_lookup`), and a builtin kind has neither; the
 * shape the rest of the checker already uses for a builtin operator is a
 * targeted arm beside the `str + str` one, which is what this is.
 *
 * THE AGREEMENT IS THE OPERAND TYPES BEING EQUAL, which is stricter than
 * "compatible" on purpose and costs nothing: `Array[F32, 8]`, `Array[F32, 9]`
 * and `Array[F32]` are three types (T3's strict rule, unchanged by T4), so
 * "same type" is the base relation here, and anything weaker would be
 * inventing a coercion inside an operator. TWO departures exist, both
 * BROADCASTS rather than coercions: a scalar operand (below) and two tensor
 * operands numpy's broadcasting rule admits (tensor_bcast_types: trailing
 * alignment, then the per-axis stretch), for the rank pairs the gate in the
 * body admits (equal ranks, or a rank-1 against a rank-2).
 *
 * A SCALAR OPERAND (classifier C3) is the first departure from
 * "both sides are the same type", and it is a BROADCAST, not a coercion: the
 * result is the TENSOR's type, every element pairs with the same scalar, and
 * the scalar keeps its full `float` precision into the kernel — it is never
 * narrowed to the storage format first (@ref velo_tensor_binop_sf says why).
 * Both operand orders are admitted, because `1.0 - t` and `1.0 / t` are shapes
 * a program writes and two of the four operators do not commute.
 *
 * The ONE thing it cannot decide is a DYNAMIC rank-1 length, where both
 * operands are `Array[T]` and the extents are known only at the constructor.
 * That is the standing rule's other half — a violation is a compile error where
 * the compiler can see it and a FAULT where it cannot (DEC-4-FAULT-SEAM)
 * — so two dynamic operands are ACCEPTED here and the kernel's shape
 * disagreement becomes a positioned runtime fault on both backends.
 *
 * @param op one of + - * / // % ** and the bitwise ops; everything but those
 *           seven gets a message naming what the language defines.
 */
type_t
check_tensor_binary(tc_t *tc, const velo_ast_node_t *node, velo_token_kind_t op,
                    type_t l, type_t r)
{
    if (velo_ast_tensor_binop(op) < 0) {
        /* FIRST, so that `t & 2` names the operator set rather than the
         * operand kinds — the operator is what the program has to change. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "only '+', '-', '*', '/', '//', '%%' and '**' are defined for "
                "tensors (elementwise); got %s and %s",
                tn(l), tn(r));
        return scalar(TY_ANY);
    }
    if (l.kind != TY_ARRAY || r.kind != TY_ARRAY) {
        return check_tensor_scalar(tc, node, op, l, r);
    }
    if (op == VELO_TOK_SLASH && !tensor_div_dtype_ok(tc, node, l)) {
        return scalar(TY_ANY);
    }
    if (op == VELO_TOK_STARSTAR && !tensor_pow_ok(tc, node, l, r)) {
        return scalar(TY_ANY);
    }
    if (l.dtype != r.dtype) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "elementwise arithmetic needs one storage format on both "
                "sides, got %s and %s",
                tn(l), tn(r));
        return scalar(TY_ANY);
    }
    /* WHICH RANK PAIRS BROADCAST is a gate on top of the rule: equal ranks,
     * and a rank-1 operand onto a rank-2 one (`x.matmul(w) + b`). The rule
     * itself, tensor_bcast_types, is numpy's whole rule, so admitting more
     * pairs is this test alone. */
    if (l.ndim != r.ndim &&
        !((l.ndim == 2 && r.ndim == 1) || (l.ndim == 1 && r.ndim == 2))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "elementwise arithmetic needs the same rank on both sides, or "
                "a rank-1 tensor against a rank-2 one, got %s (rank %u) and "
                "%s (rank %u)",
                tn(l), (unsigned)l.ndim, tn(r), (unsigned)r.ndim);
        return scalar(TY_ANY);
    }
    /* THE AGREEMENT RULE IS PER AXIS, AND IT SPLITS ON WHAT IS KNOWN:
     * two statically-known extents are settled here, where the compiler
     * can see them, and a pair with a `_` on either side is settled at RUN
     * TIME. That is DEC-4-FAULT-SEAM applied to shapes — a compile error
     * where the compiler can see the violation, a fault where it cannot.
     * Both kernels compute the same broadcast shape at run time
     * (`velo_lang_array_binop` / `velo_cgtensor_binop`, through tensorkern.h's
     * `velo_tensor_bcast_shape`) and refuse a pair that has none. The FUSED
     * path's `velo_cgtensor_fuse_ok` / `velo_lang_array_fuse_ok` compare
     * extents (and ranks) for EQUALITY, so a broadcasting chain declines
     * fusion on BOTH backends and runs the unfused kernels — identically,
     * which is why it is a performance note and not a divergence. */
    {
        type_t out;
        uint8_t axis = 0;
        if (!tensor_bcast_types(l, r, &out, &axis)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "elementwise arithmetic needs the same shape on both "
                    "sides, or an extent of 1 to broadcast; %s and %s "
                    "disagree on axis %u",
                    tn(l), tn(r), (unsigned)axis);
            return scalar(TY_ANY);
        }
        return out;
    }
}

/* One BINARY node given its LEFT operand's type, already checked by the
 * caller. check_binary checks the left operand itself; check_binary_spine
 * (below) supplies it for every node of a flat chain so the chain's left
 * spine is a loop, not recursion. */
/* ---- ordering of tuples -------------------------------------------------
 * `(a, b) < (c, d)` is lexicographic, as in Python. It is rewritten in place to
 * the comparisons of the positions, `a < c or (a == c and b < d)`, so neither
 * backend sees a new construct. The positions of an operand are used up to
 * twice, so an operand must be PURE and cheap to repeat: a name, a literal, a
 * field or constant-index read of those, or a tuple literal of them. Anything
 * else is refused with a hint to bind it to a name first. */

#define TUPLE_ORDER_MAX 4

bool
tc_tuple_operand_pure(const velo_ast_node_t *e)
{
    switch (e->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BOOL:
    case VELO_AST_CHAIN_REF: /* a chain operand, evaluated once */
        return true;
    case VELO_AST_ATTR:
        return tc_tuple_operand_pure(e->a);
    case VELO_AST_UNARY:
        return e->op == VELO_TOK_MINUS && tc_tuple_operand_pure(e->a);
    case VELO_AST_INDEX: {
        int64_t k;
        return e->b != NULL && const_int_index(e->b, &k) &&
               tc_tuple_operand_pure(e->a);
    }
    case VELO_AST_TUPLE:
        for (size_t i = 0; i < e->items.count; i++) {
            if (!tc_tuple_operand_pure(e->items.items[i])) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* Is @p e a None, or a list / dict / set / tuple literal of constants? It
 * reads nothing, so evaluating it first or last is the same. Such a literal
 * takes its type from the dunder's parameter (`[] in obj`), which the direct
 * call supplies and the prelude helper's own type parameter cannot, so a
 * reflected `in` keeps the direct call for it. */
static bool
reflected_const_literal(const velo_ast_node_t *e)
{
    switch (e->kind) {
    case VELO_AST_NONE:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BOOL:
        return true;
    case VELO_AST_LIST:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_TUPLE:
        for (size_t i = 0; i < e->items.count; i++) {
            if (!reflected_const_literal(e->items.items[i])) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* Can `==` and `<` both be trusted on a position of this type? Numbers, str,
 * char, bytes and (recursively) tuples of those; a struct would compare its
 * `==` by identity. */
static bool
tuple_order_elem_ok(type_t t)
{
    if (is_number(t) || t.kind == TY_STRING || t.kind == TY_CHAR ||
        t.kind == TY_BYTES) {
        return true;
    }
    if (t.kind == TY_TUPLE && t.nelems >= 1 && t.nelems <= TUPLE_ORDER_MAX &&
        t.elems != NULL) {
        for (uint32_t i = 0; i < t.nelems; i++) {
            /* a NULL position is `any`, which does not order */
            if (t.elems[i] == NULL || !tuple_order_elem_ok(*t.elems[i])) {
                return false;
            }
        }
        return true;
    }
    return false;
}

/* A fresh copy of position @p i of @p x (a tuple literal's own item, else a
 * constant-index read). NULL on out of memory. */
velo_ast_node_t *
tc_tuple_pos(const velo_ast_node_t *x, uint32_t i)
{
    static const char *const idx_text[] = {"0",  "1",  "2",  "3", "4",  "5",
                                           "6",  "7",  "8",  "9", "10", "11",
                                           "12", "13", "14", "15"};
    if (x->kind == VELO_AST_TUPLE) {
        return velo_ast_clone(x->items.items[i]);
    }
    velo_ast_node_t *ix = derive_node(VELO_AST_INDEX, x);
    velo_ast_node_t *pos = derive_node(VELO_AST_INT, x);
    if (ix == NULL || pos == NULL) {
        velo_ast_free(ix);
        velo_ast_free(pos);
        return NULL;
    }
    pos->text = idx_text[i];
    pos->text_len = i < 10 ? 1 : 2;
    ix->a = velo_ast_clone(x);
    ix->b = pos;
    if (ix->a == NULL) {
        velo_ast_free(ix);
        return NULL;
    }
    return ix;
}

static velo_ast_node_t *
tuple_order_bin(const velo_ast_node_t *at, velo_token_kind_t op,
                velo_ast_node_t *a, velo_ast_node_t *b)
{
    velo_ast_node_t *n = derive_node(VELO_AST_BINARY, at);
    if (n == NULL || a == NULL || b == NULL) {
        velo_ast_free(n);
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    n->op = op;
    n->a = a;
    n->b = b;
    return n;
}

/* lt(A, B) from position @p i on: the last position compares with `<` (or
 * `<=` when @p or_equal), every earlier one is `ai < bi or (ai == bi and
 * <the rest>)`. */
static velo_ast_node_t *
tuple_order_build(const velo_ast_node_t *at, const velo_ast_node_t *x,
                  const velo_ast_node_t *y, uint32_t i, uint32_t n,
                  bool or_equal)
{
    if (i + 1 == n) {
        return tuple_order_bin(at, or_equal ? VELO_TOK_LE : VELO_TOK_LT,
                               tc_tuple_pos(x, i), tc_tuple_pos(y, i));
    }
    velo_ast_node_t *lt = tuple_order_bin(at, VELO_TOK_LT, tc_tuple_pos(x, i),
                                          tc_tuple_pos(y, i));
    velo_ast_node_t *eq = tuple_order_bin(at, VELO_TOK_EQ, tc_tuple_pos(x, i),
                                          tc_tuple_pos(y, i));
    velo_ast_node_t *rest = tuple_order_build(at, x, y, i + 1, n, or_equal);
    velo_ast_node_t *both = tuple_order_bin(at, VELO_TOK_KW_AND, eq, rest);
    if (lt == NULL || both == NULL) {
        velo_ast_free(lt);
        velo_ast_free(both);
        return NULL;
    }
    return tuple_order_bin(at, VELO_TOK_KW_OR, lt, both);
}

/* Rewrite the ordering comparison @p node of two tuples of @p n positions in
 * place. False after reporting (an error or out of memory). */
static bool
tuple_order_rewrite(tc_t *tc, const velo_ast_node_t *node, uint32_t n)
{
    velo_ast_node_t *nd = (velo_ast_node_t *)node;
    bool swap = node->op == VELO_TOK_GT || node->op == VELO_TOK_GE;
    bool or_equal = node->op == VELO_TOK_LE || node->op == VELO_TOK_GE;
    const velo_ast_node_t *x = swap ? node->b : node->a;
    const velo_ast_node_t *y = swap ? node->a : node->b;
    velo_ast_node_t *top = tuple_order_build(node, x, y, 0, n, or_equal);
    if (top == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    velo_ast_free(nd->a);
    velo_ast_free(nd->b);
    nd->op = top->op;
    nd->a = top->a;
    nd->b = top->b;
    top->a = NULL;
    top->b = NULL;
    velo_ast_free(top);
    return true;
}

/* ---- ordering of lists ---------------------------------------------------
 * Two lists of one element type order lexicographically, like Python's: the
 * checker rewrites `a < b` into `_list_cmp(a, b) < 0`, a call of a private
 * prelude helper (stdlib/prelude.velo) that compares the elements with `<`,
 * so a nested list recurses through the helper's own monomorphization and
 * neither backend learns an operator. */

/* Is @p n a type annotation spelling the plain name @p name? */
static bool
annot_names(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_TYPE && n->text_len == len &&
           memcmp(n->text, name, len) == 0;
}

/* Does struct @p sdecl declare `def __lt__(self, o: <itself>) -> bool`? Read
 * off the annotations (a dunder's are mandatory), so a mismatched `__lt__` is
 * refused at the list comparison rather than inside the prelude's body; an
 * annotation through a type alias is refused too. */
static bool
struct_lt_takes_itself(const velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *m = method_lookup(sdecl, "__lt__", 6);
    return m != NULL && m->items.count == 2 &&
           annot_names(m->items.items[1]->a, sdecl->text, sdecl->text_len) &&
           annot_names(m->a, "bool", 4);
}

bool
list_order_elem_ok(type_t t)
{
    if (tuple_order_elem_ok(t)) {
        return true;
    }
    if (t.kind == TY_STRUCT) {
        return t.sdecl != NULL && struct_lt_takes_itself(t.sdecl);
    }
    if (enum_ordered_pair(t, t)) {
        return true;
    }
    return t.kind == TY_LIST && t.elem != NULL && list_order_elem_ok(*t.elem);
}

const char *
prelude_helper_callee(const tc_t *tc, const char *alias, const char *own)
{
    for (size_t i = 0; i < tc->nimports; i++) {
        const velo_ast_node_t *imp = tc->imports[i];
        if (imp->derived && imp->mod_id == tc->cur_mod) {
            return alias;
        }
    }
    uint16_t pm = 0;
    return tc_prelude_mod(tc, &pm) && pm == tc->cur_mod ? own : NULL;
}

/* Does a List of @p t answer `in` through the `==` its elements have, the
 * `_in_eq` rewrite: an enum, a struct declaring `__eq__`, or a tuple / list /
 * set / dict that compares by value (the scalars have their own native
 * scan)? */
static bool
in_list_elem_eq_ok(type_t t)
{
    switch (t.kind) {
    case TY_ENUM:
        return true;
    case TY_STRUCT:
        return t.sdecl != NULL && method_lookup(t.sdecl, "__eq__", 6) != NULL;
    case TY_TUPLE:
    case TY_LIST:
    case TY_SET:
    case TY_DICT:
        return value_eq_ok(t);
    default:
        return false;
    }
}

/* `x in xs` over a List @p r of the optional @p want, of a sum whose `==` is
 * structural, or of an enum, a struct with `__eq__` or a value-compared
 * container (@p sum_eq: the element's own `==`): rewritten off the provisional
 * pass to
 * `_in_opt(x, xs) == True` / `_in_eq(x, xs) == True`, whose body compares
 * with the `==` both backends share (the optional's: None equals only None;
 * the sum's: its variants' `__eq__`). A None left operand over such a sum
 * takes `_in_opt` (@p sum_eq false): the sum absorbs the None payload, so
 * `T | None` is the sum. x first, as Python evaluates it. */
static type_t
in_list_rewrite(tc_t *tc, const velo_ast_node_t *node, type_t l, type_t r,
                type_t want, bool sum_eq)
{
    if (!assignable(l, want)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'in' tests %s against this %s, but the left operand is %s",
                tc_a(tn(want)), tn(r), tn(l));
        return scalar(TY_BOOL);
    }
    if (tc->quiet) {
        return scalar(TY_BOOL);
    }
    const char *callee =
        sum_eq
            ? prelude_helper_callee(tc, VELO_PRELUDE_HELPER(in_eq), "_in_eq")
            : prelude_helper_callee(tc, VELO_PRELUDE_HELPER(in_opt), "_in_opt");
    if (callee == NULL) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, node,
            "internal: 'in' over a list of optionals, sums or values with an "
            "`==` needs the prelude; load the program through the "
            "loader");
        return scalar(TY_BOOL);
    }
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, node);
    velo_ast_node_t *fn =
        derive_named(VELO_AST_IDENT, node, callee, (uint32_t)strlen(callee));
    velo_ast_node_t *yes = derive_node(VELO_AST_BOOL, node);
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    if (call == NULL || fn == NULL || yes == NULL ||
        !ast_items_append(&call->items, n->a)) {
        velo_ast_free(call);
        velo_ast_free(fn);
        velo_ast_free(yes);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    call->a = fn;
    n->a = call;
    if (!ast_items_append(&call->items, n->b)) {
        velo_ast_free(yes);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    yes->flag = true;
    n->b = yes;
    n->op = VELO_TOK_EQ;
    return check_binary(tc, node);
}

/* Check the ordering comparison @p node of the lists @p l and @p r and, off
 * the provisional pass, rewrite it in place to `_list_cmp(a, b) <op> 0`. */
static type_t
list_order(tc_t *tc, const velo_ast_node_t *node, type_t l, type_t r)
{
    const type_t *el = l.elem != NULL ? l.elem : r.elem;
    if (el == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "ordering comparison of two lists of unknown element type: "
                "annotate one of them");
        return scalar(TY_BOOL);
    }
    if ((l.elem != NULL && r.elem != NULL && !type_same(l.elem, r.elem)) ||
        !list_order_elem_ok(*el)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "ordering comparison of lists needs one element type that "
                "orders (a number, str, char, bytes, a tuple of those, a "
                "struct with __lt__ or a list of those), got %s and %s",
                tn(l), tn(r));
        return scalar(TY_BOOL);
    }
    if (tc->quiet) {
        return scalar(TY_BOOL);
    }
    const char *callee =
        prelude_helper_callee(tc, VELO_PRELUDE_HELPER(list_cmp), "_list_cmp");
    if (callee == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: ordering comparison of lists needs the prelude; "
                "load the program through the loader");
        return scalar(TY_BOOL);
    }
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, node);
    velo_ast_node_t *fn =
        derive_named(VELO_AST_IDENT, node, callee, (uint32_t)strlen(callee));
    velo_ast_node_t *zero = derive_node(VELO_AST_INT, node);
    velo_ast_node_t *n = (velo_ast_node_t *)node;
    if (call == NULL || fn == NULL || zero == NULL ||
        !ast_items_append(&call->items, n->a)) {
        velo_ast_free(call);
        velo_ast_free(fn);
        velo_ast_free(zero);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    call->a = fn;
    n->a = call;
    if (!ast_items_append(&call->items, n->b)) {
        velo_ast_free(zero);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    zero->text = "0";
    zero->text_len = 1;
    n->b = zero;
    /* Both lists are typed: the helper call reads them armed. */
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, call->items.items[0], l);
    tc_arm_checked_arg(tc, call->items.items[1], r);
    type_t t = check_binary(tc, node);
    tc->narmed = mark;
    return t;
}

static type_t
check_binary_with(tc_t *tc, const velo_ast_node_t *node, type_t l)
{
    /* Hoisted because a switch label cannot open a scope for it; the dummy
     * init is never read (try_arith_dunder fills it whenever it returns
     * true). */
    type_t dunder_ret = scalar(TY_ANY);
    velo_token_kind_t op = node->op;
    if (op == VELO_TOK_KW_AND || op == VELO_TOK_KW_OR) {
        /* BOOL-only, bool-returning (the truthiness removal): `a and b` /
         * `a or b` are short-circuit boolean operators, nothing more. The
         * old value-returning join (`x or 0` as a default) is gone — write
         * the explicit form (velo has no ternary; a mut + if reads fine). */
        require_bool_cond(tc, l, node->a, "an 'and'/'or' operand");
        /* the right operand runs only on the left's deciding edge */
        tc_narrow_save_t sv;
        tc_narrow_enter(tc, node->a, op == VELO_TOK_KW_AND, &sv);
        type_t r = check_expr(tc, node->b);
        tc_narrow_leave(tc, &sv);
        require_bool_cond(tc, r, node->b, "an 'and'/'or' operand");
        return scalar(TY_BOOL);
    }
    if (op == VELO_TOK_PERCENT && l.kind == TY_STRING) {
        if (node->a->kind == VELO_AST_STRING) {
            return tc_format_percent(tc, node);
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%%' formatting needs a string literal on the left: use an "
                "f-string, or format(x, \"spec\") for one value");
        return scalar(TY_STRING);
    }
    type_t r = eq_literal_takes_left(op, l, node->b)
                   ? check_expr_expected(tc, node->b, l)
                   : tc_set_bulk_operand(tc, op, l, node->b);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    switch (op) {
    case VELO_TOK_EQ:
    case VELO_TOK_NE:
        /* A struct that declares `__eq__` OVERRIDES identity: `a == b` on two
         * of its values dispatches to it (structural equality). The rewrite
         * lowers to an ordinary method call, so no backend sees `__eq__` — but
         * not under `quiet` (the provisional pass must not mutate; the answer
         * is bool either way, and the real pass rewrites). `struct == None` and
         * a cross-type pair have different `sdecl`s, so they keep identity. */
        if (!tc->quiet && l.kind == TY_STRUCT && r.kind == TY_STRUCT &&
            l.sdecl != NULL && l.sdecl == r.sdecl &&
            method_lookup(l.sdecl, "__eq__", 6) != NULL) {
            return rewrite_eq_dispatch(tc, (velo_ast_node_t *)node,
                                       op == VELO_TOK_NE, l, r);
        }
        /* A sum compares by its variants' `__eq__` when every variant has
         * one, by identity when none has (velo_ast_sum_eq_form, the rule both
         * backends read); a mix has no one meaning. Against the sum itself or
         * one of its variant structs. */
        if (!tc->quiet && (l.kind == TY_SUM || r.kind == TY_SUM)) {
            const type_t *s = l.kind == TY_SUM ? &l : &r;
            const type_t *o = l.kind == TY_SUM ? &r : &l;
            bool pair =
                (o->kind == TY_SUM && o->sdecl == s->sdecl) ||
                (o->kind == TY_STRUCT && struct_in_sum(s->sdecl, o->sdecl));
            if (pair && s->sdecl != NULL &&
                velo_ast_sum_eq_form(s->sdecl) == VELO_AST_SUM_EQ_MIXED) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%s' on the sum %s: some of its variants declare "
                        "__eq__ and some do not; give every variant one "
                        "(@derive[eq]) or none (identity)",
                        op == VELO_TOK_EQ ? "==" : "!=", tn(*s));
                return scalar(TY_BOOL);
            }
        }
        /* Two containers of the same type compare STRUCTURALLY by value —
         * list/tuple element-wise, set by membership, dict by key->value. The
         * VM walks the values; the C backend lowers the container types it
         * represents (a nested/struct-holding container declines to the VM). */
        if (container_eq_ok(l, r)) {
            return scalar(TY_BOOL);
        }
        if (tc_optional_eq(tc, node, &l, &r)) {
            return scalar(TY_BOOL);
        }
        /* Otherwise equality is defined only between comparable, compatible
         * operands — numbers with numbers, strings with strings, references
         * with references (identity). A file / socket / channel / function, or
         * a cross-class pair (int vs str, int vs None), has no meaningful
         * equality and would run only on the VM's degenerate tag-dispatched
         * path (the C backend fail-to-emits it), so reject it and keep the
         * backends in lockstep. */
        if (!eq_comparable(l, r)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%s' is not defined for %s and %s",
                    op == VELO_TOK_EQ ? "==" : "!=", tn(l), tn(r));
        }
        return scalar(TY_BOOL);
    case VELO_TOK_LT:
    case VELO_TOK_LE:
    case VELO_TOK_GT:
    case VELO_TOK_GE:
        /* A struct that defines `__lt__` (and/or `__le__`) is ORDERED: the
         * ordering operators dispatch to it (the dunder protocol). `<`/`>`
         * use `__lt__` — `a > b` is `b.__lt__(a)` — and `<=`/`>=` use `__le__`,
         * so a struct that defines only `__lt__` is sortable (all `sorted`
         * needs) while `<=`/`>=` still require their own `__le__`. Only for two
         * values of the SAME struct, and not under `quiet` (the provisional
         * pass must not mutate; the result is bool either way). A None receiver
         * faults, exactly as `None < x` does in Python. */
        if (!tc->quiet && l.kind == TY_STRUCT && r.kind == TY_STRUCT &&
            l.sdecl != NULL && l.sdecl == r.sdecl) {
            bool le = op == VELO_TOK_LE || op == VELO_TOK_GE;
            const char *dunder = le ? "__le__" : "__lt__";
            if (method_lookup(l.sdecl, dunder, 6) != NULL) {
                /* `>`/`>=` reflect: `a > b` is `b.__lt__(a)`. Operands that
                 * could have side effects go through the prelude helper so `a`
                 * still evaluates first, as in Python; pure ones (names,
                 * fields, constants) call the dunder directly. */
                bool swap = op == VELO_TOK_GT || op == VELO_TOK_GE;
                velo_ast_node_t *n = (velo_ast_node_t *)node;
                type_t rewritten;
                if (swap &&
                    !(tc_tuple_operand_pure(n->a) &&
                      tc_tuple_operand_pure(n->b)) &&
                    rewrite_reflected_dispatch(tc, n,
                                               op == VELO_TOK_GT
                                                   ? VELO_REFLECTED_GT
                                                   : VELO_REFLECTED_GE,
                                               l, r, &rewritten)) {
                    return rewritten;
                }
                velo_ast_node_t *recv = swap ? n->b : n->a;
                velo_ast_node_t *arg = swap ? n->a : n->b;
                n->a = NULL;
                n->b = NULL;
                velo_ast_node_t *eargs[1] = {arg};
                return build_dunder_call(tc, n, recv, eargs, 1, dunder, 6,
                                         swap ? &r : &l, swap ? &l : &r);
            }
        }
        /* Two tuples order lexicographically (see tuple_order_rewrite). */
        if (l.kind == TY_TUPLE && r.kind == TY_TUPLE) {
            if (l.nelems != r.nelems || l.nelems == 0 || l.elems == NULL ||
                r.elems == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "ordering comparison of tuples needs the same number "
                        "of elements, got %s and %s",
                        tn(l), tn(r));
                return scalar(TY_BOOL);
            }
            if (l.nelems > TUPLE_ORDER_MAX) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "ordering comparison of tuples is limited to %d "
                        "elements, got %u",
                        TUPLE_ORDER_MAX, l.nelems);
                return scalar(TY_BOOL);
            }
            for (uint32_t i = 0; i < l.nelems; i++) {
                if (l.elems[i] == NULL || r.elems[i] == NULL ||
                    !tuple_order_elem_ok(*l.elems[i]) ||
                    !tuple_order_elem_ok(*r.elems[i]) ||
                    !(((is_number(*l.elems[i]) && is_number(*r.elems[i])) ||
                       l.elems[i]->kind == r.elems[i]->kind))) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "ordering comparison of tuples needs numbers, "
                            "strings, chars, bytes or tuples of them at each "
                            "position, got %s and %s",
                            tn(l), tn(r));
                    return scalar(TY_BOOL);
                }
            }
            if (!tc_tuple_operand_pure(node->a) ||
                !tc_tuple_operand_pure(node->b)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "bind a tuple operand that is not a name, field, "
                        "constant index or tuple literal to a name first");
                return scalar(TY_BOOL);
            }
            if (tc->quiet) {
                return scalar(TY_BOOL);
            }
            if (!tuple_order_rewrite(tc, node, l.nelems)) {
                return scalar(TY_BOOL);
            }
            return check_binary(tc, node);
        }
        if (l.kind == TY_LIST && r.kind == TY_LIST) {
            return list_order(tc, node, l, r);
        }
        /* Otherwise ordering is defined on numbers, between two strings (byte-
         * lexicographic — what lets a generic `sorted[T]` compare `List[str]`),
         * and between two chars (by code point — a char is int-represented, so
         * this reuses the int ops). A chained comparison (`a < b < c`) stays
         * numbers-only. */
        /* Two bytes order unsigned byte-lexicographically through the SAME
         * helper and opcodes as two strings: the
         * VM's node_is_string admits the kind, codegen keys on CT_STRING.
         * A str/bytes MIX is refused here like every other mix. */
        if (!((is_number(l) && is_number(r)) ||
              (l.kind == TY_STRING && r.kind == TY_STRING) ||
              (l.kind == TY_BYTES && r.kind == TY_BYTES) ||
              (l.kind == TY_CHAR && r.kind == TY_CHAR) ||
              enum_ordered_pair(l, r))) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, node,
                "ordering comparison requires two numbers, two strings, two "
                "bytes, two chars, two lists, two values of one enum that is "
                "not @flags, or two structs with __lt__/__le__, got %s and %s",
                tn(l), tn(r));
        }
        return scalar(TY_BOOL);
    case VELO_TOK_KW_IN: {
        /* A struct that defines `__contains__` backs membership: `x in obj`
         * dispatches to `obj.__contains__(x)` (the dunder protocol). */
        if (r.kind == TY_STRUCT && r.sdecl != NULL &&
            method_lookup(r.sdecl, "__contains__", 12) != NULL) {
            if (tc->quiet) {
                return scalar(TY_BOOL);
            }
            velo_ast_node_t *n = (velo_ast_node_t *)node;
            type_t rewritten;
            if (!(tc_tuple_operand_pure(n->a) && tc_tuple_operand_pure(n->b)) &&
                !reflected_const_literal(n->a) &&
                rewrite_reflected_dispatch(tc, n, VELO_REFLECTED_IN, l, r,
                                           &rewritten)) {
                /* `x` evaluates before `obj`, as in Python. */
                return rewritten;
            }
            velo_ast_node_t *recv = n->b; /* obj */
            velo_ast_node_t *arg = n->a;  /* x */
            n->a = NULL;
            n->b = NULL;
            velo_ast_node_t *cargs[1] = {arg};
            return build_dunder_call(tc, n, recv, cargs, 1, "__contains__", 12,
                                     &r, &l);
        }
        /* Membership `x in c` (bool). `c` is a container and `x` is tested
         * against its element (list/set), its key (dict), or as a substring
         * (str). Both backends dispatch off the container's own type — the VM
         * on its runtime kind, the C backend on ctype_of(c) — so nothing is
         * recorded here. `not in` was desugared to `not (x in c)` in the
         * parser. */
        type_t want;
        switch (r.kind) {
        case TY_STRING:
            want = scalar(TY_STRING); /* substring */
            break;
        case TY_BYTES:
            /* DEC-B-10, Python's rule: `int in b` is BYTE
             * membership (an int outside 0..255 simply answers False, no
             * fault; a bool is its 0/1), `bytes in b` is a SUBSEQUENCE test
             * (the empty bytes is always present). Both backends read the
             * LEFT operand's static kind to pick the test — the VM through
             * OP_IN's arg (compiler.c), codegen through type_is_bytes on the
             * container plus the key's ctype — since at run time a bytes and
             * a str are one object and an int key cannot be sniffed. A str
             * or char key is a mix and refused. */
            if (l.kind == TY_BYTES || l.kind == TY_INT || l.kind == TY_BOOL ||
                l.kind == TY_ANY) {
                return scalar(TY_BOOL);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'in' on bytes tests an int (a byte value) or a bytes (a "
                    "subsequence), got %s",
                    tn(l));
            return scalar(TY_BOOL);
        case TY_LIST:
        case TY_SET:
            want = r.elem != NULL ? *r.elem : scalar(TY_ANY);
            break;
        case TY_DICT:
            want = r.key != NULL ? *r.key : scalar(TY_ANY);
            break;
        case TY_SHARED_DICT:
            if (!tc_shared_txn_op(tc, node->b, node)) {
                return scalar(TY_BOOL);
            }
            want = r.key != NULL ? *r.key : scalar(TY_ANY);
            break;
        case TY_SERVED_DICT:
            return tc_served_in(tc, node, l, r);
        case TY_SHARED_SET:
            if (!tc_shared_txn_op(tc, node->b, node)) {
                return scalar(TY_BOOL);
            }
            want = r.elem != NULL ? *r.elem : scalar(TY_ANY);
            break;
        case TY_SHARED_LIST:
            /* A search of one snapshot: the plain List copied out of it. */
            r = tc_shared_snapshot_slot(tc, &((velo_ast_node_t *)node)->b, node,
                                        r, "in");
            if (r.kind == TY_ANY) {
                return scalar(TY_BOOL);
            }
            want = r.elem != NULL ? *r.elem : scalar(TY_ANY);
            break;
        case TY_ENUM:
            /* `f in x` on a `@flags` enum: are all of f's bits set in x —
             * `(x & f) == f`. Both operands must be the same flags enum. */
            if (both_flags_enums(l, r)) {
                return scalar(TY_BOOL);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    enum_is_flags(r.sdecl)
                        ? "'in' on a '@flags' enum tests a member of the same "
                          "enum, got %s"
                        : "'in' needs a '@flags' enum on the right to test "
                          "membership, got the plain enum %s",
                    enum_is_flags(r.sdecl) ? tn(l) : tn(r));
            return scalar(TY_BOOL);
        default:
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'in' needs a str, bytes, list, dict, or set on the right, "
                    "got %s",
                    tn(r));
            return scalar(TY_BOOL);
        }
        /* A list may hold any element type, but membership compares by value:
         * the scalars scan natively, and an enum, a struct declaring `__eq__`
         * or a value-comparable container goes through its `==`
         * (in_list_elem_eq_ok). set elements and dict keys are already
         * restricted to scalars, so only a list can trip the refusal. */
        if (r.kind == TY_LIST && want.kind == TY_OPTIONAL &&
            want.elem != NULL && opt_elem_eq_ok(*want.elem)) {
            return in_list_rewrite(tc, node, l, r, want, false);
        }
        if (r.kind == TY_LIST && want.kind == TY_SUM && want.sdecl != NULL &&
            velo_ast_sum_eq_form(want.sdecl) == VELO_AST_SUM_EQ_STRUCTURAL) {
            /* `None in xs` asks only for a None element: the optional
             * helper, whose `x` takes the sum's None */
            return in_list_rewrite(tc, node, l, r, want, l.kind != TY_NONE);
        }
        if (r.kind == TY_LIST && in_list_elem_eq_ok(want)) {
            /* The element's `==` is the helper body's own: a scalar slot
             * compare would not be an enum's, a struct's or a container's. */
            return in_list_rewrite(tc, node, l, r, want, l.kind != TY_NONE);
        }
        if (r.kind == TY_LIST && want.kind != TY_INT && want.kind != TY_FLOAT &&
            want.kind != TY_STRING && want.kind != TY_BYTES &&
            want.kind != TY_BOOL && want.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'in' on a list of %s is not supported yet (a scalar, an "
                    "enum, a struct declaring __eq__, or a tuple, list, set "
                    "or dict of scalars)",
                    tn(want));
            return scalar(TY_BOOL);
        }
        if (!tc->failed && !assignable(l, want)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'in' tests %s against this %s, but the left operand is %s",
                    tc_a(tn(want)), tn(r), tn(l));
        }
        return scalar(TY_BOOL);
    }
    case VELO_TOK_PERCENT:
    case VELO_TOK_AMP:
    case VELO_TOK_PIPE:
    case VELO_TOK_CARET:
    case VELO_TOK_SHL:
    case VELO_TOK_SHR:
        /* `%` DISPATCHES TOO (X2 census DG4) — the same ONE-copy call `/`
         * makes: it shares this case with the bitwise operators, which
         * never dispatch because no __and__/__or__/__xor__/shift dunders
         * exist (census: unproposed); the op guard keeps & | ^ << >>
         * numeric-only. */
        if (op == VELO_TOK_PERCENT && l.kind == TY_STRUCT && l.sdecl != NULL &&
            try_arith_dunder(tc, node, arith_dunder_of(op), l, &r,
                             &dunder_ret)) {
            return dunder_ret;
        }
        /* `50ms | 300KB` is a bitwise OR of two ints, never a deadline plus
         * a size: refused whatever the context. */
        if (op == VELO_TOK_PIPE &&
            ((node->a != NULL && node->a->kind == VELO_AST_DURATION &&
              tc_is_size_literal(node->b)) ||
             (node->b != NULL && node->b->kind == VELO_AST_DURATION &&
              tc_is_size_literal(node->a)))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'|' between a duration and a size is a bitwise OR of "
                    "two ints, not a deadline and a memory budget");
            return scalar(TY_INT);
        }
        /* `|`/`&`/`^` on two values of the SAME `@flags` enum stay in the
         * enum type — combining and testing bits never leaves the distinct
         * type. `%`/`<<`/`>>` (and any enum/int mix) stay rejected: a shifted
         * flag is not a member-bit combination. */
        if ((op == VELO_TOK_AMP || op == VELO_TOK_PIPE ||
             op == VELO_TOK_CARET) &&
            both_flags_enums(l, r)) {
            return l;
        }
        /* Two bools stay a bool (`True & False` is False, Python's rule); a
         * bool beside an int is the int it stands for (`True & 3` is 1). */
        if (velo_token_is_bool_bitop(op) && l.kind == TY_BOOL &&
            r.kind == TY_BOOL) {
            return scalar(TY_BOOL);
        }
        if ((op == VELO_TOK_AMP || op == VELO_TOK_PIPE ||
             op == VELO_TOK_CARET) &&
            (l.kind == TY_SET || r.kind == TY_SET || l.kind == TY_DICT ||
             r.kind == TY_DICT || tc_kind_is_shared_keyed(l.kind) ||
             tc_kind_is_shared_keyed(r.kind))) {
            return tc_set_bulk_binary(tc, (velo_ast_node_t *)node, l, r);
        }
        if (l.kind == TY_ARRAY || r.kind == TY_ARRAY) {
            return check_tensor_binary(tc, node, op, l, r);
        }
        /* A float `%` takes the divisor's sign like Python's: it needs a
         * float on either side and a number on the other. */
        if (op == VELO_TOK_PERCENT && is_number(l) && is_number(r) &&
            (l.kind == TY_FLOAT || r.kind == TY_FLOAT)) {
            return scalar(TY_FLOAT);
        }
        if (!is_int_like(l.kind) || !is_int_like(r.kind)) {
            /* Empty for `& | ^ << >>` — they share this case and have no
             * dunder, so only `%` can carry a hint here. */
            char hbuf[64];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s, got %s and %s%s",
                    op == VELO_TOK_PERCENT ? "'%' requires numbers"
                                           : "'bitwise operator' requires "
                                             "integer operands",
                    tn(l), tn(r), arith_dunder_hint(op, l, hbuf, sizeof hbuf));
        }
        return scalar(TY_INT);
    case VELO_TOK_SLASH:
        /* `/` DISPATCHES TOO, through the same one copy the arithmetic
         * operators use. It needs the call here rather than in the `default`
         * arm below because true division has its own case (its result is
         * always float, unlike + - *), so it never reaches that arm — which is
         * exactly the shape that would have let a second, drifting copy of the
         * dispatch grow. `a / b` -> `a.__truediv__(b)`; the name is Python's,
         * and `pathlib` is the reason the operator was wanted. */
        if (l.kind == TY_STRUCT && l.sdecl != NULL &&
            try_arith_dunder(tc, node, arith_dunder_of(op), l, &r,
                             &dunder_ret)) {
            return dunder_ret;
        }
        if (l.kind == TY_ARRAY || r.kind == TY_ARRAY) {
            return check_tensor_binary(tc, node, op, l, r);
        }
        if (!is_number(l) || !is_number(r)) {
            char hbuf[64];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "division requires numbers, got %s and %s%s", tn(l), tn(r),
                    arith_dunder_hint(op, l, hbuf, sizeof hbuf));
        }
        return scalar(TY_FLOAT); /* true division is always float */
    default:                     /* + - * // ** */
        /* A struct that defines the matching arithmetic dunder backs the
         * operator (the dunder protocol, // and ** joined in DG2) —
         * see try_arith_dunder, which holds the rule and is also called
         * from the `/` case above. Unlike a numeric op the dunder's own
         * signature fixes the operand and result types, so a non-number
         * RHS like `Vec2 * int -> Vec2` is expressible. On ints, `//`
         * keeps its runtime FAULT on a zero divisor — the dunder form is
         * whatever the method body says, no fault edge attached. */
        {
            /* NULL for an operator with no dunder — the guard is what
             * stops strlen(NULL). */
            const char *dunder = arith_dunder_of(op);
            if (dunder != NULL && l.kind == TY_STRUCT && l.sdecl != NULL &&
                try_arith_dunder(tc, node, dunder, l, &r, &dunder_ret)) {
                return dunder_ret;
            }
        }
        /* ELEMENTWISE TENSOR ARITHMETIC. Tested BEFORE the
         * string arm only because both are "either operand is this kind, so
         * the other one had better be too" and the order between two such arms
         * cannot matter. */
        if (l.kind == TY_ARRAY || r.kind == TY_ARRAY) {
            return check_tensor_binary(tc, node, op, l, r);
        }
        if (op == VELO_TOK_MINUS &&
            (l.kind == TY_SET || r.kind == TY_SET || l.kind == TY_DICT ||
             r.kind == TY_DICT || tc_kind_is_shared_keyed(l.kind) ||
             tc_kind_is_shared_keyed(r.kind))) {
            return tc_set_bulk_binary(tc, (velo_ast_node_t *)node, l, r);
        }
        /* `+` also concatenates two strings — or two byte strings:
         * bytes + bytes -> bytes over the SAME concat helper, and
         * a str/bytes pair is the mixing error, never a conversion. */
        if (op == VELO_TOK_PLUS &&
            (l.kind == TY_STRING || r.kind == TY_STRING || l.kind == TY_BYTES ||
             r.kind == TY_BYTES)) {
            if (l.kind != r.kind) {
                char hbuf[160];
                tc_fail(
                    tc, VELO_ERROR_LANG_TYPE, node,
                    "'+' cannot mix %s and %s%s", tn(l), tn(r),
                    l.kind == TY_OPTIONAL
                        ? tc_optional_hint_if(l, node->a, hbuf, sizeof hbuf)
                        : tc_optional_hint_if(r, node->b, hbuf, sizeof hbuf));
                return scalar(TY_ANY);
            }
            return scalar(l.kind);
        }
        /* `s * n` repeats; a count of 0 or below gives "". A bool is no count,
         * and bytes do not repeat. */
        if (op == VELO_TOK_STAR && l.kind == TY_STRING && r.kind == TY_INT) {
            return scalar(TY_STRING);
        }
        /* `n * s`: the same repeat, the count written first (the backends
         * read the operand types; evaluation stays in source order). */
        if (op == VELO_TOK_STAR && l.kind == TY_INT && r.kind == TY_STRING) {
            return scalar(TY_STRING);
        }
        /* `xs + ys`, `xs * n`, `n * xs` over Lists: a fresh List, the call the
         * rewrite produces (tc_list_binary). */
        if ((op == VELO_TOK_PLUS && l.kind == TY_LIST && r.kind == TY_LIST) ||
            (op == VELO_TOK_STAR &&
             ((l.kind == TY_LIST && r.kind == TY_INT) ||
              (l.kind == TY_INT && r.kind == TY_LIST)))) {
            return tc_list_binary(tc, (velo_ast_node_t *)node, l, r);
        }
        if (!is_number(l) || !is_number(r)) {
            char hbuf[160];
            const velo_ast_node_t *on = l.kind == TY_OPTIONAL   ? node->a
                                        : r.kind == TY_OPTIONAL ? node->b
                                                                : NULL;
            if (on != NULL) {
                tc_optional_test_hint(on, hbuf, sizeof hbuf);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "arithmetic requires numbers, got %s and %s%s", tn(l),
                    tn(r),
                    on != NULL ? hbuf
                               : arith_dunder_hint(op, l, hbuf, sizeof hbuf));
            return scalar(TY_ANY);
        }
        /* int stays int; any float widens the result to float. */
        if (l.kind == TY_FLOAT || r.kind == TY_FLOAT) {
            return scalar(TY_FLOAT);
        }
        return scalar((l.kind == TY_ANY || r.kind == TY_ANY) ? TY_ANY : TY_INT);
    }
}

/* ---- comparison chains --------------------------------------------------
 * `a < b == c` is Python's `a < b and b == c` with b evaluated once. The
 * checker LINKS the parsed chain (velo_ast_chain_linked): each comparison
 * becomes an ordinary comparison node over VELO_AST_CHAIN_REF leaves (a
 * literal operand is cloned instead), appended after the operands and
 * checked -- and rewritten, a dunder or a tuple ordering -- like any
 * comparison, so every operand type a lone comparison takes chains too. */

struct tc_chain_ctx {
    type_t types[VELO_AST_CHAIN_MAX + 1];
    size_t count;
};

/* Operand @p k of @p chain as one side of a link: a clone of a literal, else
 * a reference. NULL on out of memory. */
static velo_ast_node_t *
chain_operand_use(const velo_ast_node_t *chain, size_t k)
{
    const velo_ast_node_t *e = chain->items.items[k];
    if (velo_ast_chain_operand_cloned(e)) {
        return velo_ast_clone(e);
    }
    velo_ast_node_t *ref = derive_node(VELO_AST_CHAIN_REF, e);
    if (ref != NULL) {
        ref->aux = (int32_t)k;
    }
    return ref;
}

/* `ref(a) <op> ref(b)` over operands @p a and @p b of @p chain. NULL on out
 * of memory. */
static velo_ast_node_t *
chain_cmp_new(const velo_ast_node_t *chain, velo_token_kind_t op, size_t a,
              size_t b)
{
    velo_ast_node_t *bin = derive_node(VELO_AST_BINARY, chain->items.items[a]);
    velo_ast_node_t *l = chain_operand_use(chain, a);
    velo_ast_node_t *r = chain_operand_use(chain, b);
    if (bin == NULL || l == NULL || r == NULL) {
        velo_ast_free(bin);
        velo_ast_free(l);
        velo_ast_free(r);
        return NULL;
    }
    bin->op = op;
    bin->a = l;
    bin->b = r;
    return bin;
}

/* Link @p i of a range tail (VELO_AST_CHAIN's op): the link after `lo` is
 * True (the range is tested once both bounds are in, as Python builds it),
 * the one after `hi` is `lo <= x and x < hi`, negated for `not in`. NULL on
 * out of memory. */
static velo_ast_node_t *
chain_range_link_new(const velo_ast_node_t *chain, size_t i)
{
    size_t n = (size_t)chain->aux;
    if (i == n - 2) {
        velo_ast_node_t *t = derive_node(VELO_AST_BOOL, chain->items.items[i]);
        if (t != NULL) {
            t->flag = true;
        }
        return t;
    }
    velo_ast_node_t *both = derive_node(VELO_AST_BINARY, chain->items.items[i]);
    velo_ast_node_t *ge = chain_cmp_new(chain, VELO_TOK_LE, n - 1, n - 2);
    velo_ast_node_t *lt = chain_cmp_new(chain, VELO_TOK_LT, n - 2, n);
    if (both == NULL || ge == NULL || lt == NULL) {
        velo_ast_free(both);
        velo_ast_free(ge);
        velo_ast_free(lt);
        return NULL;
    }
    both->op = VELO_TOK_KW_AND;
    both->a = ge;
    both->b = lt;
    if (velo_ast_chain_op(chain, i) != VELO_AST_CHAIN_OP_NOT_IN) {
        return both;
    }
    velo_ast_node_t *not_node = derive_node(VELO_AST_UNARY, both);
    if (not_node == NULL) {
        velo_ast_free(both);
        return NULL;
    }
    not_node->op = VELO_TOK_KW_NOT;
    not_node->a = both;
    return not_node;
}

/* Comparison @p i of @p chain as its link node. NULL on out of memory. */
static velo_ast_node_t *
chain_link_new(const velo_ast_node_t *chain, size_t i)
{
    if (chain->op == VELO_TOK_KW_IN && i + 2 >= (size_t)chain->aux) {
        return chain_range_link_new(chain, i);
    }
    static const velo_token_kind_t tok[8] = {
        VELO_TOK_LT, VELO_TOK_LE, VELO_TOK_GT,    VELO_TOK_GE,
        VELO_TOK_EQ, VELO_TOK_NE, VELO_TOK_KW_IN, VELO_TOK_KW_IN};
    velo_ast_chain_op_t code = velo_ast_chain_op(chain, i);
    velo_ast_node_t *bin = derive_node(VELO_AST_BINARY, chain->items.items[i]);
    velo_ast_node_t *a = chain_operand_use(chain, i);
    velo_ast_node_t *b = chain_operand_use(chain, i + 1);
    if (bin == NULL || a == NULL || b == NULL) {
        velo_ast_free(bin);
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    bin->op = tok[code];
    bin->a = a;
    bin->b = b;
    if ((code == VELO_AST_CHAIN_OP_IN || code == VELO_AST_CHAIN_OP_NOT_IN) &&
        b->kind == VELO_AST_TUPLE) {
        /* `x in (a, b)` tests membership in the literal's elements; the
         * operand stays a tuple for the next link's `==`. */
        b->kind = VELO_AST_LIST;
    }
    if (code != VELO_AST_CHAIN_OP_NOT_IN) {
        return bin;
    }
    velo_ast_node_t *not_node = derive_node(VELO_AST_UNARY, bin);
    if (not_node == NULL) {
        velo_ast_free(bin);
        return NULL;
    }
    not_node->op = VELO_TOK_KW_NOT;
    not_node->a = bin;
    return not_node;
}

/* Append @p chain's links. False on out of memory (the chain unchanged). */
static bool
chain_link(velo_ast_node_t *chain)
{
    size_t n = (size_t)chain->aux;
    size_t total = 2 * n + 1;
    velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
        (void *)chain->items.items, total * sizeof *grown);
    if (grown == NULL) {
        return false;
    }
    chain->items.items = grown;
    chain->items.cap = total;
    for (size_t i = 0; i < n; i++) {
        velo_ast_node_t *link = chain_link_new(chain, i);
        if (link == NULL) {
            for (size_t j = 0; j < i; j++) {
                velo_ast_free(chain->items.items[n + 1 + j]);
            }
            return false;
        }
        chain->items.items[n + 1 + i] = link;
    }
    chain->items.count = total;
    return true;
}

static bool
kind_is_shared(ty_kind_t k)
{
    return k == TY_SHARED_LIST || k == TY_SHARED_DICT || k == TY_SHARED_SET;
}

type_t
check_chain(tc_t *tc, const velo_ast_node_t *node)
{
    velo_ast_node_t *chain = (velo_ast_node_t *)node;
    bool range_tail = node->op == VELO_TOK_KW_IN;
    if (range_tail && sig_lookup(tc, "range", 5) != NULL) {
        /* The parser read `x in range(...)` as the builtin; a task named
         * `range` means something else there. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'in range(...)' is the builtin range, but a task named "
                "'range' is declared: write the comparison out");
        return scalar(TY_BOOL);
    }
    size_t n = (size_t)node->aux;
    if (n < 2 || n > VELO_AST_CHAIN_MAX ||
        (node->items.count != n + 1 && !velo_ast_chain_linked(node))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: a malformed comparison chain");
        return scalar(TY_BOOL);
    }
    /* Linking is structural and the same on every check, so it is done
     * under `quiet` too (no type decides a link's shape). */
    if (!velo_ast_chain_linked(node) && !chain_link(chain)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    /* On the heap: the checker recurses through check_chain, and a frame
     * holding a type per operand would blow the per-frame budget. */
    struct tc_chain_ctx *cx = calloc(1, sizeof *cx);
    if (cx == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_BOOL);
    }
    cx->count = n + 1;
    cx->types[0] = check_expr(tc, node->items.items[0]);
    const struct tc_chain_ctx *saved = tc->chain_ctx;
    for (size_t i = 0; i < n && !tc->failed; i++) {
        cx->types[i + 1] = check_expr(tc, node->items.items[i + 1]);
        if (tc->failed) {
            break;
        }
        velo_ast_chain_op_t code = velo_ast_chain_op(node, i);
        if ((code == VELO_AST_CHAIN_OP_IN ||
             code == VELO_AST_CHAIN_OP_NOT_IN) &&
            kind_is_shared(cx->types[i + 1].kind)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i + 1],
                    "'in' on a shared %s inside a comparison chain: write "
                    "the comparisons out with 'and'",
                    tn(cx->types[i + 1]));
            break;
        }
        const velo_ast_node_t *rc = node->items.items[i + 1];
        if ((code == VELO_AST_CHAIN_OP_IN ||
             code == VELO_AST_CHAIN_OP_NOT_IN) &&
            rc->kind == VELO_AST_CALL && rc->a != NULL &&
            rc->a->kind == VELO_AST_IDENT && rc->a->text_len == 5 &&
            memcmp(rc->a->text, "range", 5) == 0 &&
            sig_lookup(tc, "range", 5) == NULL) {
            /* The parser made a last `in range(lo, hi)` a range tail. */
            if (i + 1 < n) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, rc,
                        "'in range(...)' in a comparison chain must be its "
                        "last comparison: write the bounds out (`lo <= x < "
                        "hi`)");
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, rc,
                        "'in range(...)' in a comparison chain takes only "
                        "range(hi) or range(lo, hi), step 1: write the "
                        "test out");
            }
            break;
        }
        /* A range tail's x, lo and hi are ints, as range's are. */
        if (range_tail && i + 2 >= n) {
            for (size_t k = i; k <= i + 1; k++) {
                if (!is_int_like(cx->types[k].kind)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[k],
                            "'in range(...)' needs ints, got %s",
                            tn(cx->types[k]));
                    break;
                }
            }
            if (tc->failed) {
                break;
            }
        }
        tc->chain_ctx = cx;
        type_t t = check_expr(tc, node->items.items[n + 1 + i]);
        tc->chain_ctx = saved;
        require_bool_cond(tc, t, node->items.items[n + 1 + i],
                          "a comparison in a chain");
    }
    free(cx);
    return scalar(TY_BOOL);
}

type_t
check_chain_ref(tc_t *tc, const velo_ast_node_t *node)
{
    const struct tc_chain_ctx *ctx = tc->chain_ctx;
    if (ctx == NULL || node->aux < 0 || (size_t)node->aux >= ctx->count) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: a chain operand read outside its chain");
        return scalar(TY_ANY);
    }
    return ctx->types[node->aux];
}

type_t
check_binary(tc_t *tc, const velo_ast_node_t *node)
{
    return check_binary_with(tc, node, check_expr(tc, node->a));
}

/* check_expr's tail for one checked node: the recorded type, the await's
 * cancel point, and the fully-static residue check. Shared by check_expr and
 * the iterative chain walk below. */
void
check_expr_post(tc_t *tc, const velo_ast_node_t *node, type_t t)
{
    record_node_type(tc, node, t);
    if (node->kind == VELO_AST_AWAIT) {
        flow_park(tc, node); /* a cancel lands at an await */
    }
    /* Fully-static invariant (the recording check, which all three backends
     * run): every value expression must resolve to a concrete static type. A
     * residual TY_ANY here is the checker giving up on inference — a
     * forward-reference call to an unannotated task (defined after its caller),
     * an unannotated *args / **kwargs element used as a value, or a value with
     * no inferrable type. Under static typing that is an error, not a silently
     * boxed value: the fix is to annotate (or introduce a sum type), never to
     * box. Guarded by !tc->failed so it reports at the leaf-most untypable node
     * and never cascades, and by !tc->infer_pass so it does not fire on a
     * self-call during an unannotated task's provisional first pass (that call
     * is re-checked with the concrete return type — see check_task). TY_SUM is
     * a distinct static kind here (it is TY_SUM internally and projects to
     * VELO_LT_SUM), so sum-typed values are not caught. No exemptions: an
     * `await` of an untyped future is rejected at VELO_AST_AWAIT itself (which
     * sets tc->failed, so the !tc->failed guard skips it here), so a value
     * expression that reaches here as TY_ANY is always an inference give-up to
     * fix by annotating — never a boxed async residue. */
    if (tc->types != NULL && !tc->failed && !tc->infer_pass &&
        t.kind == TY_ANY) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, node,
            "expression has no static type — the checker could not infer one; "
            "annotate it (or the task/method it comes from). Common causes: a "
            "call to an unannotated task/method whose return type is not known "
            "here (a forward reference, or a recursive unannotated method — "
            "method returns are not inferred), or an unannotated "
            "*args/**kwargs "
            "element");
    }
}

/* A flat chain (`a + b + c + ...`) is a BINARY node whose left operand is a
 * BINARY node, as deep as the chain is long. Walking it by recursion cost
 * ~4 KB of C stack a term, so the spine is checked
 * bottom-up in a loop: collect the BINARY nodes down the left operands, check
 * the leftmost non-BINARY operand, then each node in turn with its left
 * operand's type in hand -- the SAME order of checks, diagnostics and
 * rewrites the recursion made (a dunder rewrite mutates the node in place, so
 * the parent still reads its left operand through the same pointer). */
type_t
check_binary_spine(tc_t *tc, const velo_ast_node_t *top)
{
    const velo_ast_node_t **spine = NULL;
    size_t n = 0;
    if (!velo_ast_spine_collect(top, &spine, &n)) {
        tc->coro_spawn_stmt_ok = false;
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, top, "out of memory");
        return scalar(TY_ANY);
    }
    /* An armed node down the spine is typed already (tc_arm_checked_arg):
     * the walk starts at the shallowest one, which answers its own check. */
    for (size_t i = 1; i < n && tc->narmed != 0; i++) {
        if (tc_is_armed(tc, spine[i])) {
            n = i;
            break;
        }
    }
    const velo_ast_node_t *c = spine[n - 1]->a;
    /* check_expr_impl consumes the bare-statement permission at the top of the
     * chain; every operand below sees it cleared. */
    tc->coro_spawn_stmt_ok = false;
    type_t t = check_expr(tc, c);
    size_t rewritten = 0;
    for (size_t i = n; i-- > 0;) {
        const velo_ast_node_t *node = spine[i];
        /* A dunder rewrite checks the new call's receiver, the left operand
         * just checked: answer it from the type in hand. */
        const velo_ast_node_t *saved_recv = tc->checked_recv;
        type_t saved_recv_type = tc->checked_recv_type;
        tc->checked_recv = node->a;
        tc->checked_recv_type = t;
        t = check_binary_with(tc, node, t);
        tc->checked_recv = saved_recv;
        tc->checked_recv_type = saved_recv_type;
        check_expr_post(tc, node, t);
        /* A struct's arithmetic dunder rewrites the node into a method call
         * on its left operand, so a chain of them becomes a nest of calls
         * the tree walkers past the checker recurse on: bound how many. */
        if (node->kind != VELO_AST_BINARY &&
            ++rewritten == VELO_AST_DUNDER_CHAIN_MAX + 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "an operator chain over a struct's dunder methods "
                    "(`__add__` ...) is limited to %d operators; split it "
                    "into named parts",
                    VELO_AST_DUNDER_CHAIN_MAX);
        }
    }
    free((void *)spine);
    return t;
}

/* A rewritten dunder chain (`a + b + c` over a struct) is a dunder CALL whose
 * receiver is a dunder CALL, as deep as the chain is long; a re-check would
 * walk it by recursion through the call checker. Checked bottom-up in a loop
 * instead, like check_binary_spine: the innermost receiver first, then each
 * call with its receiver's type answered from tc->checked_recv -- the same
 * order of checks and diagnostics the recursion made. */
type_t
check_dunder_call_chain(tc_t *tc, const velo_ast_node_t *top)
{
    const velo_ast_node_t **chain = NULL;
    size_t n = 0;
    if (!velo_ast_dunder_chain_collect(top, &chain, &n)) {
        tc->coro_spawn_stmt_ok = false;
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, top, "out of memory");
        return scalar(TY_ANY);
    }
    /* The bare-statement permission belongs to the top call alone. */
    bool coro_stmt_ok = tc->coro_spawn_stmt_ok;
    tc->coro_spawn_stmt_ok = false;
    /* A receiver naming no local is a module or type name the call checker
     * resolves itself (`m.__f__()`): the innermost call is checked whole. */
    const velo_ast_node_t *base = chain[n - 1]->a->a;
    size_t todo = n;
    type_t t;
    if (base->kind == VELO_AST_IDENT &&
        sym_find(tc, base->text, base->text_len) == NULL) {
        todo = n - 1;
        t = check_expr_impl(tc, chain[todo]);
        check_expr_post(tc, chain[todo], t);
    } else {
        t = check_expr(tc, base);
    }
    const velo_ast_node_t *saved_recv = tc->checked_recv;
    type_t saved_recv_type = tc->checked_recv_type;
    for (size_t i = todo; i-- > 0;) {
        const velo_ast_node_t *node = chain[i];
        tc->checked_recv = node->a->a;
        tc->checked_recv_type = t;
        tc->coro_spawn_stmt_ok = i == 0 && coro_stmt_ok;
        t = check_expr_impl(tc, node);
        check_expr_post(tc, node, t);
    }
    tc->checked_recv = saved_recv;
    tc->checked_recv_type = saved_recv_type;
    free((void *)chain);
    return t;
}
