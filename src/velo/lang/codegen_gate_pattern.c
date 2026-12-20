/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_gate_pattern.c
 * @brief C backend gates: range shapes, match patterns and comprehensions.
 *
 * The `range(...)` call shapes, the per-subject match-pattern gates (list,
 * sequence, tuple, dict, any, int, str, enum) and the comprehension gate.
 */

#include <stdbool.h>
#include <stddef.h> /* size_t */
#include <stdint.h>

#include "velo/lang/ast.h"                   /* velo_ast_visit */
#include "velo/lang/codegen_expr_internal.h" /* container_elem_takes_none */
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/string.h" /* velo_lang_parse_int_literal */
#include "velo/lang/token.h"  /* VELO_TOK_KW_AND / _OR */

/* A `range(...)` CALL with 1-3 native int args (the count-driven loop is int64,
 * so `range(3.0)` can't slip in). The step's sign/value is not checked here. */
bool
range_args_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    if (!call_is(call, VELO_AST_CALL_BUILTIN_RANGE) || call->items.count < 1 ||
        call->items.count > 3) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (ctype_of(arg) != CT_INT || !native_expr_ok(cg, mod, arg)) {
            return false;
        }
    }
    return true;
}

/* True if @p call's range step is a known POSITIVE int literal (or the default
 * step 1 when omitted): the loop count is computed with the fast, infallible
 * formula and the step is known non-zero. A non-literal or negative step takes
 * the for-loop's general path (a runtime step==0 fault + a step-sign branch).
 */
bool
range_step_pos_literal(const velo_ast_node_t *call)
{
    if (call->items.count < 3) {
        return true;
    }
    const velo_ast_node_t *step = call->items.items[2];
    int64_t v = 0;
    return step != NULL && step->kind == VELO_AST_INT &&
           velo_lang_parse_int_literal(step->text, step->text_len, &v) && v > 0;
}

/* True if @p call's range step is a known NON-ZERO int literal (negative
 * allowed): the count is irange_len's total formula and the step cannot fault.
 */
bool
range_step_literal_nonzero(const velo_ast_node_t *call)
{
    if (call->items.count < 3) {
        return true;
    }
    const velo_ast_node_t *step = call->items.items[2];
    const velo_ast_node_t *lit = step;
    if (lit != NULL && lit->kind == VELO_AST_UNARY &&
        lit->op == VELO_TOK_MINUS) {
        lit = lit->a;
    }
    int64_t v = 0;
    return lit != NULL && lit->kind == VELO_AST_INT &&
           velo_lang_parse_int_literal(lit->text, lit->text_len, &v) && v != 0;
}

/* @ref range_step_literal_sign (codegen_gate_internal.h). */
int
range_step_literal_sign(const velo_ast_node_t *call)
{
    if (range_step_pos_literal(call)) {
        return 1;
    }
    return range_step_literal_nonzero(call) ? -1 : 0;
}

/* A `range(...)` a range VALUE / comprehension can lower: int args AND a
 * positive int-literal step (velo_cgrange_new's len formula and the
 * comprehension loop assume a known positive step). A for-loop is more
 * permissive (native_range_ok). */
bool
range_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    return range_args_ok(cg, mod, call) && range_step_pos_literal(call);
}

/* A `for x in range(...)` the native backend can lower: any int-arg range,
 * including a negative or computed (non-literal) step — lower_native_loop_open
 * computes the count for either direction and faults on a zero step, matching
 * the interpreters. */
bool
native_range_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node)
{
    return range_args_ok(cg, mod, node->b);
}

static bool native_seq_pattern_ok(const cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *pat, bool tuple,
                                  int depth);
static bool native_pat_fields_ok(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *pat,
                                 const velo_ast_node_t *sd, int depth);

/* An or-pattern @p sub sitting at a tuple position, a struct field or a list
 * element: every alternative is a wildcard, a literal of the position's own
 * type (the rule a lone literal there follows), or -- at a mixed-tuple-typed
 * position, or at a list-represented element (@p list_elem) a same-typed
 * tuple too -- a sequence, which may bind (every alternative binds the same
 * names: the checker). The emitters: lower_seq_elem_cond (a list element's
 * literal, mixed-tuple or same-typed-tuple alternatives), lower_tuple_or_cond
 * and lower_pat_conds for the condition, and lower_or_alt_binds for the
 * matched alternative's binds. A capture alternative itself declines.
 * @p field_lits narrows a literal to the int / enum a struct field compares
 * by `==` and the str it compares by value. @p list_elem is true only under
 * a List (or same-typed tuple) subject's sequence, whose emitters walk a
 * same-typed-tuple alternative (lower_list_seq_cond_at / _binds_at); the
 * tuple and struct-field emitters do not. */
static bool
native_or_pos_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *sub,
                 bool field_lits, bool list_elem, int depth)
{
    for (size_t i = 0; i < sub->items.count; i++) {
        const velo_ast_node_t *alt = sub->items.items[i];
        if (alt->kind != VELO_AST_PATTERN) {
            return false;
        }
        if (alt->aux == VELO_AST_PAT_WILDCARD) {
            continue;
        }
        if (alt->aux == VELO_AST_PAT_LITERAL) {
            if (native_pattern_lit_dead(alt) || native_none_pos_ok(alt)) {
                continue;
            }
            cg_ctype_t et = ctype_of(alt);
            bool lit_ok =
                field_lits ? (et == CT_INT || et == CT_ENUM || et == CT_STRING)
                           : (et == CT_INT || et == CT_BOOL || et == CT_ENUM ||
                              et == CT_FLOAT || et == CT_STRING);
            if (lit_ok && ctype_of(alt->a) == et &&
                native_expr_ok(cg, mod, alt->a)) {
                continue;
            }
            return false;
        }
        if (alt->aux == VELO_AST_PAT_SEQUENCE && ctype_of(alt) == CT_TUPLE &&
            native_seq_pattern_ok(cg, mod, alt, true, depth + 1)) {
            continue;
        }
        if (alt->aux == VELO_AST_PAT_SEQUENCE && list_elem &&
            ctype_of(alt) == CT_LIST_I64 &&
            native_seq_pattern_ok(cg, mod, alt, false, depth + 1)) {
            continue;
        }
        return false;
    }
    return sub->items.count > 0;
}

/* A pattern matched against a List[int] subject: `_` (wildcard), a sequence
 * `[p0, …]` of a fixed length whose elements are int literals / captures /
 * wildcards, or (over a homogeneous tuple, which is stored as a list) an or
 * of such sequences, or a bare capture of the whole list
 * (cg_match_whole_capture). A mapping / struct pattern declines. */
bool
native_list_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat)
{
    if (cg_match_whole_capture(pat, CT_LIST_I64)) {
        return true;
    }
    /* An or of sequence alternatives (`case (1, 2) | (3, 4):`; reachable
     * only over a homogeneous tuple, the checker rejects an or of sequences
     * over a List): lower_list_seq_cond ORs
     * each alternative's length and element tests, lower_list_seq_binds binds
     * through the one that matched. */
    if (pat != NULL && pat->kind == VELO_AST_PATTERN &&
        pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (alt->kind != VELO_AST_PATTERN ||
                alt->aux != VELO_AST_PAT_SEQUENCE ||
                !native_seq_pattern_ok(cg, mod, alt, false, 0)) {
                return false;
            }
        }
        return pat->items.count > 0;
    }
    return native_seq_pattern_ok(cg, mod, pat, false, 0);
}

/* The reason a sequence pattern's element @p sub, of C type @p et, is not
 * admitted: the name the final decline of native_seq_pattern_ok carries. */
static const char *
seq_pos_decline_reason(const velo_ast_node_t *sub, cg_ctype_t et, bool tuple)
{
    if (sub->aux == VELO_AST_PAT_SEQUENCE) {
        if (et == CT_LIST_I64) {
            return "a nested sequence pattern at a list-represented position "
                   "does not lower natively (see its element above)";
        }
        return et == CT_TUPLE
                   ? "a nested sequence pattern does not lower natively (see "
                     "its element above)"
                   : "a nested sequence pattern at a position that is neither "
                     "a tuple nor a native list does not lower natively";
    }
    if (sub->aux == VELO_AST_PAT_STRUCT) {
        return tuple ? "a struct pattern at a tuple position whose type is "
                       "not a struct or a sum does not lower natively"
                     : "a struct pattern under a List subject does not lower "
                       "natively";
    }
    if (sub->aux == VELO_AST_PAT_LITERAL) {
        return "a literal at this sequence position does not lower natively "
               "(its type is not the slot's int, bool, enum, float or str)";
    }
    return "this sequence-pattern element does not lower natively";
}

/* The shared body of native_list_pattern_ok / native_tuple_pattern_ok. The
 * heterogeneous-tuple subject uses the same rule as a List: the element ctype
 * below is the checker's per-sub-pattern stamp either way (a tuple's stamps
 * are per-position), so one rule covers both -- two copies of it is how gate
 * drift starts. A tuple sequence's length is already pinned to the arity by
 * the checker. Nesting of sequences is capped at VELO_CG_PAT_MAX_DEPTH per
 * segment (the emitters spell the member path into a fixed buffer; a struct
 * pattern at a position starts a fresh segment).
 * @p tuple is true only for a heterogeneous-tuple SUBJECT, the one subject
 * whose emitters (lower_tuple_pat_conds / _binds) walk a nested mixed tuple
 * or struct pattern; the List arms (sync, async, generator) walk a nested
 * list-represented element, and a mixed tuple (or an or of them) at an
 * element through the tuple emitters (lower_list_seq_cond_at / _binds_at); a
 * same-typed-tuple alternative of such an or goes through
 * lower_list_seq_cond_at / _binds_at one level down. */
static bool
native_seq_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                      bool tuple, int depth)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (depth >= VELO_CG_PAT_MAX_DEPTH) {
        return CG_DECLINE(pat, "a sequence pattern nests deeper than the "
                               "native emitters spell their member path");
    }
    if (pat->aux == VELO_AST_PAT_WILDCARD) {
        return true;
    }
    if (pat->aux != VELO_AST_PAT_SEQUENCE) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        const velo_ast_node_t *sub = pat->items.items[i];
        if (sub->kind != VELO_AST_PATTERN) {
            return CG_DECLINE(pat, "a sequence pattern holds a non-pattern "
                                   "element");
        }
        if (sub->aux == VELO_AST_PAT_WILDCARD ||
            sub->aux == VELO_AST_PAT_CAPTURE) {
            continue;
        }
        /* An OR of alternatives at this position (`(1 | 2, _)`,
         * `[1 | 2, x]`, `[(1, s) | (2, s)]`): the tuple and list emitters OR
         * the alternatives' tests, a mixed-tuple alternative's through the
         * tuple emitter under either subject, a same-typed tuple's through
         * the list emitter under a list-represented one only. */
        if (sub->aux == VELO_AST_PAT_OR) {
            if (native_or_pos_ok(cg, mod, sub, false, !tuple, depth)) {
                continue;
            }
            return CG_DECLINE(sub, "an `or` pattern at this sequence position "
                                   "does not lower natively");
        }
        /* A LITERAL element compares against the slot: an int/bool/enum/float
         * by value (slot ==), a str by value (velo_cgstr_eq) — see
         * lower_seq_elem_literal_cmp. The slot storage is the ELEMENT type
         * (ctype_of(sub), checker-stamped); require the LITERAL's own type
         * (ctype_of(sub->a)) to MATCH it, or the compare reads the slot wrong.
         * The checker admits a numeric cross-kind (an int literal against a
         * float element, coerced) but does not unify them — so `case [1, y]` on
         * a List[float] would compare the raw float BITS against int 1; decline
         * it (box) and let the VM, which coerces, be authoritative. */
        cg_ctype_t et = ctype_of(sub);
        /* A literal over an element no scalar can equal (a container
         * instantiation of a generic's `T`, or another enum's member) never
         * matches on either backend: the emitters fold its test to `0`. */
        if (sub->aux == VELO_AST_PAT_LITERAL &&
            (native_pattern_lit_dead(sub) || native_none_pos_ok(sub))) {
            continue;
        }
        /* A NESTED mixed tuple: `((1, "x"), 2)` over a
         * Tuple[Tuple[int, str], int] -- the inner tuple is a by-value member
         * of the outer's C struct -- or `[(1, "x"), _]` over a
         * List[Tuple[int, str]], the element's slot holding a pointer to one
         * (lower_list_tuple_elem_conds): tested by the tuple rule one level
         * down. */
        if (sub->aux == VELO_AST_PAT_SEQUENCE && et == CT_TUPLE &&
            native_seq_pattern_ok(cg, mod, sub, true, depth + 1)) {
            continue;
        }
        /* A NESTED sequence at a position holding a LIST POINTER (a
         * same-typed tuple or a List, inside a mixed tuple: `(5, (x, y))`
         * over Tuple[int, Tuple[int, int]], or as a list-represented
         * subject's element: `[(a, b), (c, d)]` over List[Tuple[int, int]]):
         * tested and read as a List subject's sequence one level down,
         * through the member or the element's slot (lower_tuple_pat_conds /
         * _binds, lower_list_seq_cond_at / _binds_at). */
        if (sub->aux == VELO_AST_PAT_SEQUENCE && et == CT_LIST_I64 &&
            native_seq_pattern_ok(cg, mod, sub, false, depth + 1)) {
            continue;
        }
        /* A STRUCT pattern at a tuple position (`(Circle(r), n)`): the
         * position holds a struct pointer or a sum / protocol cell, tested
         * and read through like a struct field's (lower_tuple_struct_conds).
         * ONLY under a tuple subject (a mixed tuple, including one at a List
         * element, reached through the tuple=true recursion). */
        if (tuple && sub->aux == VELO_AST_PAT_STRUCT &&
            (et == CT_STRUCT || ct_is_cgproto(et))) {
            const velo_ast_node_t *nsd = pattern_struct_decl(cg, mod, sub);
            if (nsd != NULL &&
                (et != CT_STRUCT || nominal_decl(sub->rtype) == nsd) &&
                native_pat_fields_ok(cg, mod, sub, nsd, depth + 1)) {
                continue;
            }
            return CG_DECLINE(sub, "a struct pattern at this tuple position "
                                   "does not lower natively");
        }
        if (sub->aux == VELO_AST_PAT_LITERAL && ctype_of(sub->a) == et &&
            (et == CT_INT || et == CT_BOOL || et == CT_ENUM || et == CT_FLOAT ||
             et == CT_STRING) &&
            native_expr_ok(cg, mod, sub->a)) {
            continue;
        }
        return CG_DECLINE(sub, seq_pos_decline_reason(sub, et, tuple));
    }
    return true;
}

/* A struct alternative of an or at a struct-valued field (@p depth that of
 * the struct holding the field): the struct the field's type names (the
 * alternative's stamp, as for a lone nested struct sub-pattern) or, at a
 * sum / protocol valued field, one of its variants or satisfiers (matched by
 * tag at run time), its own fields admitted by the ordinary rule one level
 * down. */
static bool
native_struct_alt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *alt,
                     int depth)
{
    if (alt->kind != VELO_AST_PATTERN || alt->aux != VELO_AST_PAT_STRUCT) {
        return false;
    }
    const velo_ast_node_t *nsd = pattern_struct_decl(cg, mod, alt);
    return nsd != NULL &&
           ((ctype_of(alt) == CT_STRUCT && nominal_decl(alt->rtype) == nsd) ||
            ct_is_cgproto(ctype_of(alt))) &&
           native_pat_fields_ok(cg, mod, alt, nsd, depth + 1);
}

/* A pattern matched against a heterogeneous-tuple subject (or a bare capture
 * of the whole tuple), or an
 * OR of tuple patterns: every alternative is a
 * sequence the ordinary tuple rule admits; lower_tuple_match_arm ORs the
 * per-alternative conditions. A top-level literal alternative over a tuple
 * subject is a checker error (check_or_alt), so a non-sequence alternative is
 * declined here as a belt. */
bool
native_tuple_pattern_ok(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *pat)
{
    if (cg_match_whole_capture(pat, CT_TUPLE)) {
        return true;
    }
    if (pat != NULL && pat->kind == VELO_AST_PATTERN &&
        pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (alt->kind != VELO_AST_PATTERN ||
                alt->aux != VELO_AST_PAT_SEQUENCE ||
                !native_seq_pattern_ok(cg, mod, alt, true, 0)) {
                return false;
            }
        }
        return true;
    }
    return native_seq_pattern_ok(cg, mod, pat, true, 0);
}

/* @ref native_dict_subject (codegen_gate_internal.h). */
bool
native_dict_subject(const velo_ast_node_t *subj, cg_ctype_t st)
{
    return st == CT_DICT_SI || st == CT_DICT_II ||
           (st == CT_DICT_STRUCT && subj != NULL && subj->rtype != NULL &&
            keyed_composite_type(subj->rtype->key));
}

/* A pattern matched against a native Dict subject (native_dict_subject: a
 * str-, int- or composite-keyed Dict): `_` (wildcard), a bare capture of the
 * whole dict, or a mapping `{k: p, …}` whose keys are the dict's key ctype
 * (ct_dict_key_ok; the emitter's lookup is lower_dict_match_find) and whose
 * value sub-patterns are int literals / captures / wildcards. The dict need
 * only CONTAIN the keys. @p subj is the matched dict (a None key literal is
 * the key's NULL when its key takes None, keyed_arg_ctype). */

bool
native_dict_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                       const velo_ast_node_t *subj)
{
    /* the subject's own dict ctype: SI, II, or a composite-keyed STRUCT
     * dict (lower_dict_match_find) */
    const cg_ctype_t want_dict = ctype_of(subj);
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_WILDCARD ||
        cg_match_whole_capture(pat, want_dict)) {
        return true;
    }
    if (pat->aux != VELO_AST_PAT_MAPPING) {
        return false;
    }
    /* Every key must be the SUBJECT dict's key type — the same type the emitter
     * derives its lookup helper from — so the gate is self-sufficient rather
     * than trusting the checker's key/dict consistency check. */
    for (size_t i = 0; i + 1 < pat->items.count; i += 2) {
        const velo_ast_node_t *key = pat->items.items[i];
        const velo_ast_node_t *vp = pat->items.items[i + 1];
        if (!ct_dict_key_ok(want_dict, keyed_arg_ctype(subj, key)) ||
            !native_expr_ok(cg, mod, key) || vp->kind != VELO_AST_PATTERN) {
            return false;
        }
        /* A value CAPTURE reads the slot type-aware (lower_slot_read_open/close
         * — float reinterpret, str/struct cast), so any value type binds
         * correctly. A value LITERAL, though, is emitted as a raw int `slot ==
         * <lit>`, which is only correct when the value SLOT is int: require the
         * value type (ctype_of(vp), checker-stamped) AND the literal to both be
         * int, or a `{k: 1}` on a Dict[…,float] would compare the raw float
         * bits against int 1 (a divergence — the dict ctype is keyed on the
         * KEY, so Dict[str,float]/Dict[int,float] reach here too). A non-int
         * value literal boxes; the VM, which coerces, stays authoritative. */
        if (vp->aux == VELO_AST_PAT_WILDCARD ||
            vp->aux == VELO_AST_PAT_CAPTURE) {
            continue;
        }
        /* A literal over a value no scalar can equal (a container
         * instantiation of a generic's `T`, or another enum's member) never
         * matches on either backend: the emitters fold its test to `0`. */
        if (vp->aux == VELO_AST_PAT_LITERAL &&
            (native_pattern_lit_dead(vp) || native_none_pos_ok(vp))) {
            continue;
        }
        if (vp->aux == VELO_AST_PAT_LITERAL && ctype_of(vp) == CT_INT &&
            ctype_of(vp->a) == CT_INT && native_expr_ok(cg, mod, vp->a)) {
            continue;
        }
        return false;
    }
    return true;
}

/* The positional fields of struct pattern @p pat against its struct decl @p sd,
 * one level. A
 * nested `A(z)` is admitted where the FIELD's type is that concrete struct
 * (the field holds a `struct A *` the emitter null-tests and reads through) or
 * a sum / protocol (the field holds a cell whose object and tag the emitter
 * tests, then reads through the object cast to `struct A`). A field of a
 * different concrete struct (reachable only from a generic clone) stays
 * declined. The field's type is the
 * sub-pattern's stamped type, so a generic struct's `v: T` is
 * the subject's instance argument, whatever type variable is bound around the
 * gate. */
static bool
native_pat_fields_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                     const velo_ast_node_t *sd, int depth)
{
    if (sd == NULL || pat->items.count != sd->items.count ||
        depth >= VELO_CG_PAT_MAX_DEPTH) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        const velo_ast_node_t *sub = pat->items.items[i];
        if (sub->kind != VELO_AST_PATTERN) {
            return false;
        }
        /* A capture binds a field of ANY type (its local is typed to match); a
         * literal is int- or enum-typed (its C type is int64 / `enum <Name>`,
         * compared by ==) or a str (compared by value).
         *
         * THE FIELD'S TYPE IS THE SUB-PATTERN'S OWN STAMP: the
         * checker records on each literal / struct sub-pattern the type it is
         * matched against, with the subject's generic arguments substituted
         * (check_pattern). The field ANNOTATION is never consulted: its type
         * variable would resolve through tsubst_resolve's by-NAME fallback,
         * which names the wrong type under any active generic binding that
         * reuses the variable's name. */
        cg_ctype_t fct = ctype_of(sub);
        if (sub->aux == VELO_AST_PAT_WILDCARD) {
            continue;
        }
        if (sub->aux == VELO_AST_PAT_CAPTURE) {
            continue;
        }
        /* A literal over a field no scalar can equal (a container
         * instantiation of a generic's `T`, or another enum's member) never
         * matches: lower_pat_conds folds its test to `0`. */
        if (sub->aux == VELO_AST_PAT_LITERAL &&
            (native_pattern_lit_dead(sub) || native_none_pos_ok(sub))) {
            continue;
        }
        if (sub->aux == VELO_AST_PAT_LITERAL &&
            ((fct == CT_INT && ctype_of(sub->a) == CT_INT) ||
             (fct == CT_ENUM && ctype_of(sub->a) == CT_ENUM) ||
             (fct == CT_STRING && ctype_of(sub->a) == CT_STRING)) &&
            native_expr_ok(cg, mod, sub->a)) {
            continue;
        }
        /* An OR at a field: `P(1 | 2, "x")`, over a tuple-valued field
         * `P((1, "a") | (2, "b"), 7)`, or over a struct-valued field
         * `L(P(0, _) | P(_, 0))`: lower_pat_conds ORs the alternatives. */
        if (sub->aux == VELO_AST_PAT_OR && sub->items.count > 0 &&
            sub->items.items[0]->aux == VELO_AST_PAT_STRUCT) {
            for (size_t a = 0; a < sub->items.count; a++) {
                if (!native_struct_alt_ok(cg, mod, sub->items.items[a],
                                          depth)) {
                    return false;
                }
            }
            continue;
        }
        if (sub->aux == VELO_AST_PAT_OR) {
            if (native_or_pos_ok(cg, mod, sub, true, false, 0)) {
                continue;
            }
            return false;
        }
        /* A TUPLE-valued field: `P((1, "a"), 7)` -- the field is
         * a by-value tuple, tested by the tuple rule (literal positions
         * typed by the checker's per-position stamps). */
        if (sub->aux == VELO_AST_PAT_SEQUENCE && fct == CT_TUPLE &&
            native_seq_pattern_ok(cg, mod, sub, true, 0)) {
            continue;
        }
        if (sub->aux == VELO_AST_PAT_STRUCT &&
            (fct == CT_STRUCT || ct_is_cgproto(fct))) {
            const velo_ast_node_t *nsd = pattern_struct_decl(cg, mod, sub);
            if (nsd != NULL &&
                (fct != CT_STRUCT || nominal_decl(sub->rtype) == nsd) &&
                native_pat_fields_ok(cg, mod, sub, nsd, depth + 1)) {
                continue;
            }
        }
        return false;
    }
    return true;
}

/* A pattern matched against an `any` (tagged struct) subject: `_` (wildcard),
 * a `None` literal (or an or alternative of one; a NULL-object test that binds
 * nothing), or a struct pattern `Name(p0, …)` naming a known struct whose
 * fields are bound positionally by captures (ANY field type — the capture reads
 * the TYPED field member and its local is typed to match, the checker having
 * stamped it) / wildcards / int or enum literals compared by `==` / str
 * literals compared by value (velo_cgstr_eq; any other literal declines). An
 * enum field literal may name a DIFFERENT enum than the field's own (the
 * checker permits it, the same rule that lets `case 5:` legally match nothing
 * on a str subject) — the gate does not distinguish WHICH enum, only that both
 * sides are enum-typed; a cross-enum pair is folded to a never-matching
 * comparison by the emitter (native_pattern_lit_dead), never compared raw. A
 * literal whose own KIND differs from the field's — an int literal against an
 * enum field or vice versa — is not admitted here at all and declines the whole
 * match, distinct from the enum-vs-different-enum case above, which folds. A
 * nested struct sub-pattern `A(z)` is also admitted, where the field's type --
 * the checker's stamp on the sub-pattern, generic arguments substituted -- is
 * exactly that struct (native_pat_fields_ok). */

bool
native_any_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_WILDCARD || pattern_is_none_literal(pat)) {
        return true;
    }
    /* An or of struct alternatives (`case C(_) | S(0)`, `case C(n) | S(n)`)
     * or `None` literals: the arm emitters OR each alternative's whole test,
     * then bind through the matched one (lower_or_alt_binds). */
    if (pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (pattern_is_none_literal(alt)) {
                continue;
            }
            if (alt->kind != VELO_AST_PATTERN ||
                alt->aux != VELO_AST_PAT_STRUCT ||
                !native_pat_fields_ok(cg, mod, alt,
                                      pattern_struct_decl(cg, mod, alt), 0)) {
                return false;
            }
        }
        return pat->items.count > 0;
    }
    if (pat->aux != VELO_AST_PAT_STRUCT) {
        return false;
    }
    return native_pat_fields_ok(cg, mod, pat, pattern_struct_decl(cg, mod, pat),
                                0);
}

/* A pattern matched against a scalar subject of ctype @p want (int -- a char
 * too --, float or bool): `_` (wildcard), a bare name (capture), a literal of
 * the subject's own ctype (matched by C `==`, which is the VM's typed EQ for a
 * same-kind pair), or an or-pattern of such literals / wildcards, less its
 * dead alternatives (native_or_alt_dead). A mixed int/float literal
 * declines. */
bool
native_scalar_pattern_ok(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *pat, cg_ctype_t want)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_WILDCARD:
    case VELO_AST_PAT_CAPTURE:
        return true;
    case VELO_AST_PAT_LITERAL:
        return pat->a != NULL && ctype_of(pat->a) == want &&
               native_expr_ok(cg, mod, pat->a);
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (native_or_alt_dead(alt)) {
                continue;
            }
            if (alt->kind != VELO_AST_PATTERN ||
                (alt->aux != VELO_AST_PAT_LITERAL &&
                 alt->aux != VELO_AST_PAT_WILDCARD) ||
                !native_scalar_pattern_ok(cg, mod, alt, want)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* An int subject's pattern: native_scalar_pattern_ok at CT_INT. */
bool
native_int_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat)
{
    return native_scalar_pattern_ok(cg, mod, pat, CT_INT);
}

/* A pattern matched against a STR subject (velofmt gap G7): `_` (wildcard),
 * a string literal (matched by VALUE via velo_cgstr_eq), a CAPTURE (binds the
 * whole subject — the capture local is now typed velo_cgstr* since the checker
 * stamps the capture's type on the pattern, read by native_local_type), or an
 * or-pattern of those, less its dead alternatives (native_or_alt_dead). */
bool
native_str_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_WILDCARD:
    case VELO_AST_PAT_CAPTURE:
        return true;
    case VELO_AST_PAT_LITERAL:
        return pat->a != NULL && ctype_of(pat->a) == CT_STRING &&
               native_expr_ok(cg, mod, pat->a);
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (native_or_alt_dead(alt)) {
                continue;
            }
            if (alt->kind != VELO_AST_PATTERN ||
                (alt->aux != VELO_AST_PAT_LITERAL &&
                 alt->aux != VELO_AST_PAT_WILDCARD) ||
                !native_str_pattern_ok(cg, mod, alt)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* A pattern matched against an enum subject (an enum is int-represented, so it
 * reuses the int arm's `==` test / emitter): `_` (wildcard), an enum-member
 * literal (`Dir.NORTH` / `shapes.Dir.NORTH`, matched by ==), a CAPTURE (binds
 * the whole subject — the capture local is now typed `enum <Name>`, the checker
 * stamps it on the pattern, read by native_local_type), or an or-pattern of
 * those, less its dead alternatives (native_or_alt_dead). */
bool
native_enum_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_WILDCARD:
    case VELO_AST_PAT_CAPTURE:
        return true;
    case VELO_AST_PAT_LITERAL:
        return pat->a != NULL && ctype_of(pat->a) == CT_ENUM &&
               native_expr_ok(cg, mod, pat->a);
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (native_or_alt_dead(alt)) {
                continue;
            }
            if (alt->kind != VELO_AST_PATTERN ||
                (alt->aux != VELO_AST_PAT_LITERAL &&
                 alt->aux != VELO_AST_PAT_WILDCARD) ||
                !native_enum_pattern_ok(cg, mod, alt)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* The native collection type a comprehension @p comp builds — specialised by
 * the element (set) / key (dict) type: a str-element set is a CT_SET_STR
 * (value- deduped), a str-key dict a CT_DICT_SI, otherwise the int-slot
 * CT_SET_I64 / CT_DICT_II; a list is always CT_LIST_I64 (its element type is
 * carried in the slot). Must agree with the target the gate matches AND the
 * helper the emitter picks. */
cg_ctype_t
comp_target_ctype(const velo_ast_node_t *comp)
{
    if (comp->kind == VELO_AST_CALL && cg_comp_of(comp, NULL) != NULL) {
        return CT_LIST_I64; /* a multi-`for` one builds a list */
    }
    if (comp->aux == VELO_AST_COMP_SET) {
        cg_ctype_t ec = ctype_of(comp->a);
        return ec == CT_STRING ? CT_SET_STR
               : ec == CT_STRUCT || keyed_composite_type(comp->a->rtype)
                   ? CT_SET_STRUCT
                   : CT_SET_I64;
    }
    if (comp->aux == VELO_AST_COMP_DICT) {
        /* A str key builds SI, a struct key the by-value CT_DICT_STRUCT;
         * every other admitted key is int-valued (int/bool/enum, incl. char
         * as CT_INT — the checker's hashable_key_ok already excluded the
         * rest) and builds II. */
        cg_ctype_t kc = ctype_of(comp->a);
        return kc == CT_STRING ? CT_DICT_SI
               : kc == CT_STRUCT || keyed_composite_type(comp->a->rtype)
                   ? CT_DICT_STRUCT
                   : CT_DICT_II;
    }
    return CT_LIST_I64;
}

static bool native_comp_level_ok(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *comp, size_t flat,
                                 bool tryprop_ok);

/* The walk behind cg_comp_hoists: @c ordered is set once anything but a
 * local, a literal or a hoisted comprehension has been evaluated. */
struct comp_hoist_walk {
    const velo_ast_node_t **out;
    int n;
    bool ordered;
};

static velo_ast_visit_t
holds_comp_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    return node->kind == VELO_AST_COMPREHENSION ? VELO_AST_VISIT_STOP
                                                : VELO_AST_VISIT_DESCEND;
}

/* Whether @p n holds a comprehension at any depth. */
static bool
holds_comp(const velo_ast_node_t *n)
{
    return n != NULL && velo_ast_visit(n, holds_comp_visit, NULL);
}

/* @p n in evaluation order (operands before the operation); false when a
 * comprehension in it cannot be built ahead. */
static bool
comp_hoist_walk(const velo_ast_node_t *n, struct comp_hoist_walk *w)
{
    if (n == NULL) {
        return true;
    }
    switch (n->kind) {
    case VELO_AST_COMPREHENSION:
        if (w->ordered || w->n == CG_MAX_COMP_HOISTS) {
            return false;
        }
        w->out[w->n++] = n;
        return true;
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_CHAR:
    case VELO_AST_STRING:
    case VELO_AST_NONE:
        return true; /* a comprehension cannot rebind a local */
    case VELO_AST_INDEX:
        /* `pair[0]`: a constant index into a tuple local (a multi-target
         * loop's binder) reads a slot and cannot fault or rebind. */
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT && n->b != NULL &&
            n->b->kind == VELO_AST_INT && n->items.count == 0 &&
            n->a->rtype != NULL && n->a->rtype->kind == VELO_LT_TUPLE) {
            return true;
        }
        if (holds_comp(n)) {
            return false;
        }
        w->ordered = true;
        return true;
    case VELO_AST_CALL:
        if (cg_comp_of(n, NULL) != NULL) {
            return false; /* a multi-`for` root: no temp of its own here */
        }
        if (!comp_hoist_walk(n->a, w)) {
            return false;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arg = n->items.items[i];
            if (!comp_hoist_walk(arg->kind == VELO_AST_KWARG ? arg->a : arg,
                                 w)) {
                return false;
            }
        }
        break;
    case VELO_AST_BINARY:
        if (!comp_hoist_walk(n->a, w)) {
            return false;
        }
        if ((n->op == VELO_TOK_KW_AND || n->op == VELO_TOK_KW_OR) &&
            holds_comp(n->b)) {
            return false; /* evaluated only on one outcome */
        }
        if (!comp_hoist_walk(n->b, w)) {
            return false;
        }
        break;
    case VELO_AST_UNARY:
        if (!comp_hoist_walk(n->a, w)) {
            return false;
        }
        break;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
        for (size_t i = 0; i < n->items.count; i++) {
            if (!comp_hoist_walk(n->items.items[i], w)) {
                return false;
            }
        }
        break;
    default:
        /* A field read, an index, a conditional, a lambda, ...: opaque. */
        if (holds_comp(n)) {
            return false;
        }
        break;
    }
    w->ordered = true;
    return true;
}

int
cg_comp_hoists(const velo_ast_node_t *const *exprs, size_t n,
               const velo_ast_node_t **out)
{
    struct comp_hoist_walk w = {out, 0, false};
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *e = exprs[i];
        if (!comp_hoist_walk(e != NULL && e->kind == VELO_AST_KWARG ? e->a : e,
                             &w)) {
            return -1;
        }
    }
    return w.n;
}

int
cg_comp_elem_hoists(const velo_ast_node_t *comp, const velo_ast_node_t **out)
{
    const velo_ast_node_t *ex[2] = {comp->a, comp->b};
    return cg_comp_hoists(ex, comp->aux == VELO_AST_COMP_DICT ? 2 : 1, out);
}

bool
cg_comp_hoists_ok(const cg_t *cg, uint16_t mod,
                  const velo_ast_node_t *const *comps, int n)
{
    for (int i = 0; i < n; i++) {
        cg_ctype_t ct = ctype_of(comps[i]);
        if (!ct_is_native(ct) || ct != comp_target_ctype(comps[i]) ||
            !native_comprehension_ok(cg, mod, comps[i])) {
            return CG_DECLINE(comps[i], "a comprehension built ahead of the "
                                        "expression reading it does not "
                                        "lower natively");
        }
    }
    return true;
}

static bool native_comprehension_gate(const cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *comp,
                                      bool tryprop_ok);

/* A native-lowerable comprehension (built into a LET/assign target): its
 * iterable is any native for-loop iterable — a range, a List / Set, a Dict (its
 * keys), a str (its chars), or a rank-1 Array/Tensor (its widened elements,
 * ITER-ARRAY DEC-ITER-3) — its optional filter is a native bool, and the
 * element / key / value are natively storable. A multi-`for` one (cg_comp_of)
 * holds every level to the iterable and filter rule, its innermost element to
 * the element rule. */
bool
native_comprehension_ok(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *comp)
{
    return native_comprehension_gate(cg, mod, comp, false);
}

bool
native_comprehension_bound_ok(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *comp)
{
    return native_comprehension_gate(cg, mod, comp, true);
}

static bool
native_comprehension_gate(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *comp, bool tryprop_ok)
{
    size_t flat = 0;
    const velo_ast_node_t *outer = cg_comp_of(comp, &flat);
    if (outer == NULL) {
        return CG_DECLINE(comp, "not a comprehension");
    }
    if (flat > CG_COMP_MAX_JOINS) {
        return CG_DECLINE(comp, "a comprehension of more than 64 `for`s");
    }
    return native_comp_level_ok(cg, mod, outer, flat, tryprop_ok);
}

/* One level of comprehension @p comp: its iterable and filter, then, while
 * @p flat levels of a multi-`for` one remain, the next level (its element),
 * else the element itself. */
static bool
native_comp_level_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *comp,
                     size_t flat, bool tryprop_ok)
{
    /* The comp emitter reuses lower_native_loop_open (the for-loop's iteration)
     * and binding_ctype types the hoisted loop var over each of these, so admit
     * exactly the for-loop's CONTAINER iterable set — @ref
     * coop_for_iter_ctype_ok, the SAME predicate native_stmt_ok's VELO_AST_FOR
     * arm calls, not a second inline copy (this WAS one, independently, until
     * ITER-ARRAY folded it in too: it had drifted a comprehension over an Array
     * into an over-decline while the equivalent `for` statement lowered). The
     * range half stays comp-stricter — range_call_ok (positive-literal step) vs
     * the for-loop's native_range_ok. */
    const velo_ast_node_t *iter = comp->c;
    cg_ctype_t it = ctype_of(iter);
    if (it == CT_FILE) {
        /* `[line for line in f]` (ITER-FILE): the plain `for`
         * gate admits CT_FILE as its own disjunct SEPARATE from
         * coop_for_iter_ctype_ok (a File has no index/length, unlike every
         * member of that set), so this predicate — which only ever reads
         * coop_for_iter_ctype_ok, by design (see its own doc) — never
         * admits one either. Named here rather than left to the generic
         * decline below, matching native_coop_for_ok's own CT_FILE row. */
        return CG_DECLINE(comp,
                          "a comprehension over a File is not "
                          "supported yet (docs/iterators.md ITER-FILE) — write "
                          "a plain `for line in f:` loop with "
                          "append(), or bind `lines(f)` first for an "
                          "eager List[str]");
    }
    if (!range_call_ok(cg, mod, iter) &&
        !(coop_for_iter_ctype_ok(it) && native_expr_ok(cg, mod, iter))) {
        return false;
    }
    if (comp->items.count >= 1) {
        const velo_ast_node_t *filter = comp->items.items[0];
        if (ctype_of(filter) != CT_BOOL || !native_expr_ok(cg, mod, filter)) {
            return false;
        }
    }
    if (flat > 0) {
        return native_comp_level_ok(cg, mod, comp->a, flat - 1, tryprop_ok);
    }
    /* `[f(x)! for x in xs]`: the element is a root `!` over a non-parking
     * call. The emitter hoists it inside the innermost loop ahead of the
     * append (comp_elem_tryprop), so the error edge leaves the loops like a
     * statement-level `!` does; only a statement that builds the
     * comprehension into a local or returns it admits one. */
    if (comp->a->kind == VELO_AST_TRYPROP) {
        if (!tryprop_ok) {
            return CG_DECLINE(comp, "a `!` in a comprehension element lowers "
                                    "only where a statement binds or returns "
                                    "the comprehension, not nested or hoisted");
        }
        if (comp_elem_tryprop(cg, mod, comp) == NULL) {
            return CG_DECLINE(comp, "a `!` comprehension element lowers only "
                                    "in a list or set, over a non-parking "
                                    "fallible call");
        }
        return ct_slot_storable(ctype_of(comp->a));
    }
    /* A NESTED COMPREHENSION element (XG2: `[[y for y …] for x …]`) — the
     * value is exactly what a nested list literal produces (those already
     * lower: slot-stored velo_cglist pointers, typed render), so only the
     * ELEMENT-POSITION path was missing. LIST outer only (a set would
     * identity-dedup the pointer; a comprehension as a dict VALUE is
     * refused by the expression gate). The INNER's iterable is NOT fenced by
     * element type (DN2 removed that; see the note at the recursion). Recurses,
     * so deeper nesting rides the same arm. */
    const velo_ast_node_t *inner = cg_comp_of(comp->a, NULL);
    if (inner != NULL) {
        if (comp->aux == VELO_AST_COMP_SET || comp->aux == VELO_AST_COMP_DICT) {
            return CG_DECLINE(comp, "a comprehension element lowers only "
                                    "inside a LIST comprehension (a set "
                                    "would identity-dedup the pointer)");
        }
        /* The INNER's kind: a DICT inner is a velo_cgdict[_ii]*, which the
         * emitter's velo_list_i64* temp cannot hold (review-measured
         * uncompilable C); a SET inner rides deliberately — velo_cgset_new
         * RETURNS velo_list_i64* (the set IS an int-slot list,
         * cgobj.h). */
        if (inner->aux == VELO_AST_COMP_DICT) {
            return CG_DECLINE(comp, "a dict comprehension does not lower as "
                                    "a list element");
        }
        /* NO int-element fence on the inner iterable (DN2). XG2 added one
         * because the inner loop var was declared int64_t — and the fence was
         * STALE FROM BIRTH, not decayed: b235c9b added it in the SAME COMMIT
         * as the hoisted-local change that obsoleted it (that commit's own
         * message calls the hoisted-local typing "the natural widening path").
         * Once the var is a hoisted FUNCTION LOCAL, collect_locals types it
         * through binding_ctype like any other binding — a str inner emits
         * `velo_cgstr *c = NULL;`, not an int64_t. Do not go looking for an
         * intervening change; there is none.
         *
         * The shared-slot rule that fence sat next to is untouched and still
         * load-bearing — see the emitter arm in codegen.c and the
         * nested_comp_shared_slot case (block-scoping the inner var diverged
         * three ways). Widening the TYPES flowing through that slot is safe by
         * construction, not by luck: local_rebound_at_other_ctype probes a
         * rebinding through the SAME binding_ctype the declaration uses, so a
         * genuine collision still declines.
         * MEASURED with the fence lifted, each compiled AND run against the
         * VM: a str iterable, List[str], Set[str], Dict[str,_] keys, a List of
         * enum values, a List of STRUCTS, Dict[<enum>,_] keys (the
         * emit_enum_cname(NULL) class), and three-level nesting — all parity
         * ok, with the elements PRINTED so a representation bug could not hide
         * behind a length count. */
        return native_comprehension_ok(cg, mod, comp->a);
    }
    /* A comprehension INSIDE the element (`len([y for y in g(x)])`) is built
     * into a temp each iteration ahead of the element (the emitter's
     * element hoist; a dict comprehension's key, then its value). */
    const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
    int nh = cg_comp_elem_hoists(comp, hs);
    if (nh < 0) {
        return CG_DECLINE(comp, "a comprehension inside this element cannot "
                                "be built ahead of it");
    }
    if (!cg_comp_hoists_ok(cg, mod, hs, nh)) {
        return false;
    }
    int mark = cg_gate_comp_hoists_push(hs, nh);
    bool elem_ok =
        native_expr_ok(cg, mod, comp->a) &&
        (comp->aux != VELO_AST_COMP_DICT || comp->b == NULL ||
         comp->b->kind == VELO_AST_NONE || native_expr_ok(cg, mod, comp->b));
    cg_gate_comp_hoists_pop(mark);
    if (!elem_ok) {
        return false;
    }
    if (comp->aux == VELO_AST_COMP_DICT) {
        /* `{k: v for …}` — an int-valued key (CT_DICT_II — int/bool/enum/
         * char, ct_dict_key_ok) or a str key (CT_DICT_SI,
         * value-compared), and a value the int64 slot stores (the same rule
         * as a dict literal's value and a list comprehension's element:
         * ct_slot_storable; a bare `None` asks the dict's value type, as the
         * literal does). A by-reference value stores its pointer, the
         * aliasing the VM has too. */
        cg_ctype_t kt = ctype_of(comp->a);
        return ct_dict_key_ok(comp_target_ctype(comp), kt) && comp->b != NULL &&
               (comp->b->kind == VELO_AST_NONE
                    ? container_elem_takes_none(comp)
                    : ct_slot_storable(ctype_of(comp->b)));
    }
    /* `[expr for …]` — a bare `None` where the slot's element type takes one
     * (container_elem_takes_none), else any slot-storable element (int/bool/
     * enum as-is, a float
     * bit-reinterpreted, a str/struct/nested-container pointer stored as
     * int64), matching what emit_slot_store handles in the comprehension
     * emitter. The comprehension's hoisted loop var is typed as the
     * iterable's element (native_local_type over scan_stmt_for_binding), so a
     * pointer element lands in a pointer local. */
    cg_ctype_t et = ctype_of(comp->a);
    return comp->a->kind == VELO_AST_NONE ? container_elem_takes_none(comp)
                                          : ct_slot_storable(et);
}
