/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_patterns_sums.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * match patterns, sum types, protocols, enums and error unions.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/patterns_sums.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

void
test_tc_sum(void)
{
    /* A variant struct is assignable to its sum type (`Circle`/`Rect` -> a
     * `Shape` parameter). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "sum_ok"));
    /* A struct that is not a variant is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "sum_non_variant"));
    /* A variant must name a declared struct; a sum needs >= 2 variants. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "sum_bad_variant"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "sum_single_variant"));
    /* A sum lists each struct once; the second spelling is the error (two
     * module spellings: test_sum_dotted_variant_refused). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "sum_duplicate_variant_rejected",
            "sum type 'V' lists struct 'Tri' twice; name each variant once"));
    /* A sum is a struct reference (a pool object), so it cannot cross a channel
     * boundary (by-value, no copy) — only scalars can. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "sum_channel_rejected"));
}

void
test_tc_protocol(void)
{
    const char *shape = "protocol Shape:\n    def area(self) -> int\n\n";
    const char *sq = "struct Sq:\n    s: int\n    def area(self) -> int:\n"
                     "        \"\"\"d\"\"\"\n        return self.s\n\n";
    char src[1400];
    /* A struct that has the method satisfies the protocol (passes as an arg).
     */
    snprintf(
        src, sizeof(src),
        "%s%s"
        "task use(x: Shape) -> int:\n    \"\"\"d\"\"\"\n    return x.area()\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return use(Sq(2))\n",
        shape, sq);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(src));
    /* A struct WITHOUT the method does not satisfy it -> arg type error. */
    snprintf(
        src, sizeof(src),
        "%s"
        "struct No:\n    x: int\n\n"
        "task use(x: Shape) -> int:\n    \"\"\"d\"\"\"\n    return x.area()\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return use(No(2))\n",
        shape);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* Only the protocol's declared methods are callable on a protocol value. */
    snprintf(
        src, sizeof(src),
        "%s%s"
        "task use(x: Shape) -> int:\n    \"\"\"d\"\"\"\n    return x.nope()\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return use(Sq(2))\n",
        shape, sq);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* A protocol method signature must take self. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("protocol P:\n    def go() -> int\n\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    /* RECEIVER MUTABILITY IS PART OF THE SIGNATURE (gitea #207 S2): a `mut
     * self` method does not satisfy a `self` slot (`http.Resource` is not a
     * `Handler` by accident of sharing a method name and types) ... */
    const char *msq = "struct MSq:\n    s: int\n    def area(mut self) -> "
                      "int:\n        \"\"\"d\"\"\"\n        self.s += 1\n"
                      "        return self.s\n\n";
    snprintf(
        src, sizeof(src),
        "%s%s"
        "task use(x: Shape) -> int:\n    \"\"\"d\"\"\"\n    return x.area()\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return use(MSq(2))\n",
        shape, msq);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* ... nor a `self` method a `mut self` slot (kept symmetric: a
     * protocol's satisfiers are exactly the structs that spelled its
     * receiver) ... */
    const char *mshape = "protocol MShape:\n    def area(mut self) -> int\n\n";
    snprintf(src, sizeof(src),
             "%s%s"
             "task use(x: MShape) -> int:\n    \"\"\"d\"\"\"\n    return "
             "x.area()\n\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n    return use(Sq(2))\n",
             mshape, sq);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* ... while a `mut self` method satisfies a `mut self` slot (called
     * through a `mut` receiver, gitea #802 M3). */
    snprintf(src, sizeof(src),
             "%s%s"
             "task use(mut x: MShape) -> int:\n    \"\"\"d\"\"\"\n    return "
             "x.area()\n\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n    return use(MSq(2))\n",
             mshape, msq);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(src));
    /* A protocol value (a struct at runtime) may now cross a spawn boundary —
     * it is copy-on-written into the child (roadmap #3). */
    snprintf(src, sizeof(src),
             "%s%s"
             "task work(x: Shape) -> int:\n    \"\"\"d\"\"\"\n    return "
             "x.area()\n\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n    s: Sq = Sq(2)\n"
             "    with Domain() as d:\n        spawn work(s) inside d\n"
             "    return 0\n",
             shape, sq);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(src));
    /* A protocol slot must annotate its return (gitea #602): rejected AT
     * THE SLOT, naming the fix, not later at a call through it ... */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "protocol_slot_unannotated_return_rejected",
                          "protocol method 'bump' needs a return annotation "
                          "(write '-> None'"));
    /* ... and the `-> None` spelling of the same shape type-checks. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "protocol_slot_none_return_ok"));
    /* A fallible slot (gitea #1533): its satisfiers spell the same error
     * union, the error half names error structs, and the return is resolved
     * at the slot. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "fallible_slot_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "fallible_slot_reordered_errors_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "fallible_slot_other_error_rejected",
                          "cannot assign Fs1533Fake to 'u' of type Fs1533Up"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "fallible_slot_infallible_satisfier_rejected",
                          "cannot assign Fs1533Fake to 'u' of type Fs1533Up"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "fallible_slot_other_value_rejected",
                          "cannot assign Fs1533Fake to 'u' of type Fs1533Up"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "fallible_slot_error_half_not_error_rejected",
                          "the error half of '!' names 'error struct' types; "
                          "str is not one"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "protocol_slot_unknown_return_rejected",
                          "unknown type 'Fs1533Nope'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "fallible_slot_bang_in_infallible_rejected",
                          "'!' returns the error to the caller, so the "
                          "enclosing task must be declared fallible"));
    /* `<Enum>.of(n)` (gitea #945): the argument and arity diagnostics name
     * `Mode.of`, never the minted task. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "enum_of_wrong_arg_type",
                                            "'Mode.of' expects int, got str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "enum_of_wrong_arity",
                          "'Mode.of' takes exactly one argument, got 2"));
    /* `<Enum>.all()`: a `@flags` enum's only, and no arguments. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "enum_all_plain_rejected",
                          "'Mode.all()' needs a @flags enum: 'Mode' is a "
                          "plain enum, whose members are alternatives, not "
                          "bits"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "enum_all_wrong_arity",
                          "'Mode.all' takes no arguments, got 1"));
}

/* An or-pattern may have TUPLE alternatives of literals / `_` / nested literal
 * tuples (gitea #528); a name in an alternative, a wrong arity, a wrong
 * position type, or a non-literal alternative are refused with the reworded
 * messages. */
void
test_tc_or_pattern_tuple(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "or_pattern_tuple_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_tuple_binding_rejected",
                          "this or-pattern alternative does not bind 'x', "
                          "which the first alternative binds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_capture_alt_rejected",
                          "an or-pattern alternative cannot be a bare name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_tuple_arity_rejected",
                          "a sequence pattern of 3 elements can never match"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_tuple_type_rejected",
                          "a tuple alternative's literal of type str cannot "
                          "match a position of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_nested_tuple_type_rejected",
                          "a tuple alternative's literal of type int cannot "
                          "match a position of type float"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_mapping_alt_rejected",
                          "an or-pattern alternative must be a literal, a "
                          "struct pattern or, over a tuple, a tuple of "
                          "literals, captures, struct patterns and `_`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "or_pattern_tuple_refine_none_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "or_pattern_literal_alt_on_tuple_rejected",
                          "an or-pattern alternative must be a literal, a "
                          "struct pattern or, over a tuple, a tuple of "
                          "literals, captures, struct patterns and `_`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_tuple_alt_on_int_rejected",
                          "an or-pattern alternative must be a literal, a "
                          "struct pattern or, over a tuple, a tuple of "
                          "literals, captures, struct patterns and `_`"));
}

/* gitea #604: a struct pattern naming a struct other than a CONCRETE
 * subject's (at the top or nested in a field) is a never-matching arm and a
 * checker error; a sum / protocol subject takes the variant / satisfier rule
 * (#1172), and a generic clone's body is exempt (an arm dead for one
 * instantiation is live for another). */
void
test_tc_struct_pattern_other_struct(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_pattern_other_struct_rejected",
                          "struct pattern 'Os604B' can never match a value "
                          "of type Os604A"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "struct_pattern_other_struct_nested_rejected",
                          "struct pattern 'On604B' can never match a value "
                          "of type On604A"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "struct_pattern_generic_other_struct_rejected",
                          "struct pattern 'Og609Box' can never match a value "
                          "of type Og609A"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "struct_pattern_sum_and_protocol_ok"));
    /* gitea #1172: the same rule at a sum / protocol subject. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "struct_pattern_not_a_variant_rejected",
                          "struct pattern 'Nv1C' can never match a value "
                          "of sum type Nv1AB"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "struct_pattern_not_a_variant_nested_rejected",
                          "struct pattern 'Nn1C' can never match a value "
                          "of sum type Nn1AB"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "struct_pattern_not_a_satisfier_rejected",
                          "struct pattern 'Np1No' can never match a value "
                          "of protocol type Np1Has"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "struct_pattern_other_struct_in_generic_ok"));
}

void
test_tc_enum(void)
{
    const char *e = "enum Color:\n    RED\n    GREEN\n    BLUE\n\n";
    char src[1200];
    /* Member access + same-enum comparison + typed local are well-typed. */
    snprintf(
        src, sizeof(src),
        "%stask main() -> int:\n    \"\"\"d\"\"\"\n    c: Color = Color.RED\n"
        "    if c == Color.GREEN:\n        return 1\n    return 0\n",
        e);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(src));
    /* An unknown member is a type error. */
    snprintf(src, sizeof(src),
             "%stask main() -> int:\n    \"\"\"d\"\"\"\n    c: Color = "
             "Color.PURPLE\n"
             "    return 0\n",
             e);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* An enum is not a number — arithmetic on it is rejected. */
    snprintf(
        src, sizeof(src),
        "%stask main() -> int:\n    \"\"\"d\"\"\"\n    c: Color = Color.RED\n"
        "    return c + 1\n",
        e);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* A plain int is not assignable to an enum-typed slot. */
    snprintf(src, sizeof(src),
             "%stask main() -> int:\n    \"\"\"d\"\"\"\n    c: Color = 1\n    "
             "return 0\n",
             e);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(src));
    /* An enum IS an int at runtime, so — unlike a struct — it may cross a spawn
     * task boundary. */
    snprintf(
        src, sizeof(src),
        "%stask work(c: Color) -> int:\n    \"\"\"d\"\"\"\n    return 1\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    with Domain() as g:\n        spawn work(Color.RED) inside g\n"
        "    return 0\n",
        e);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(src));
}

void
test_tc_match(void)
{
    /* Literals, capture (binds), wildcard, guard, or-pattern — well-typed. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "match_1"));
    /* A capture binds a usable variable in the arm body. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "match_2"));
    /* Struct destructuring binds fields (typed) usable in the body. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "match_3"));
    /* Wrong struct-pattern arity is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "match_4"));
    /* An unknown struct in a pattern is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "match_5"));
    /* An or-pattern alternative that would bind is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "match_6"));
    /* Sequence patterns match a list/tuple + bind elements (typed). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "match_7"));
    /* Mapping patterns match a dict + bind values (typed). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "match_8"));
    /* A sequence pattern on a non-list subject is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "match_9"));
    /* A mapping pattern on a non-dict subject is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "match_10"));
    /* A struct pattern on a non-struct subject is rejected (a struct pattern
     * matches only a struct/sum/protocol). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "match_struct_pattern_non_struct_rejected"));
    /* A destructured sequence element is typed: binding an int element to a str
     * is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "match_11"));
}

void
test_tc_dunder_protocol(void)
{
    /* A struct with __len__/__getitem__/__contains__ backs len()/[]/in (#29
     * S5) — those universal ops dispatch to the struct's methods. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "dunder_protocol_ok"));
    /* __getitem__'s element type is known in the provisional pass too, so a
     * forward-referenced unannotated task returning obj[i] infers (matching
     * native [] and the len/contains dunders). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "getitem_dunder_infer_ok"));
    /* The dunder signatures are enforced: __len__ must return int; __contains__
     * takes self + one item. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_len_dunder_ret"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_contains_dunder_arity"));
    /* A struct with __add__/__sub__/__mul__ backs `+`/`-`/`*` — the operator
     * rewrites to the method call (#29), and the dunder's signature fixes the
     * operand/result types so `Vec2 * int` is fine. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "operator_dunder_ok"));
    /* Per-operator lookup, no cross-dispatch: `//` dispatches ONLY
     * __floordiv__ (DG2), so a struct with just __add__ still rejects it.
     * And there is no reflected
     * __radd__, so a non-struct LEFT operand (`int + Vec2`) is a type error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_operator_dunder_floordiv"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_operator_dunder_reflected"));
}

void
test_tc_arity_mismatch(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "arity_mismatch"));
}

/* int(e) is the ONE conversion out of an enum's distinct type; float(e) must
 * stay rejected (spell it float(int(e))) — the sharp edge of the admission,
 * so its regression direction (SCALAR quietly admitting every enum) is
 * pinned by message. */
static void
test_tc_float_of_enum_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_float_of_enum",
                                            "float() cannot take E"));
}

/* The error-model surface (docs/lang/error-model.md, slice 1): the full
 * positive shape checks clean; each rule fires with its exact message. */
static void
test_tc_errunion_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case_types("typecheck", "eu_ok"));
}

static void
test_tc_errunion_rejections(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_fail_nonfallible",
                          "'fail' requires the enclosing task to be declared "
                          "fallible ('-> T ! E'); it returns int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_bang_nonunion",
                          "'!' propagates a fallible result, but the "
                          "expression is int (not 'T ! E')"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_bang_nonfallible",
                          "'!' returns the error to the caller, so the "
                          "enclosing task must be declared fallible "
                          "('-> T ! E'); it returns int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_superset",
                          "'!' propagates int ! A | B, but the enclosing "
                          "task's error set (A) does not include every error "
                          "it can carry"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_superset_of_a_union",
                          "'!' propagates int ! A | B | C, but the enclosing "
                          "task's error set (A | B) does not include every "
                          "error it can carry"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_fail_outside_a_union",
                          "failing with C, which is not in this task's error "
                          "set (A | B)"));
    /* THE TWO PREMISES the C backend's bare-return passthrough rests on: a
     * `return <fallible call>` with no `!` is legal only when the returned
     * union is the task's EXACTLY. lower_eu_return_value identifies that union
     * by ctype alone (CT_ERRUNION), which is sufficient only while a wider
     * error set and a differing ok half are both refused here. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_bare_return_wider_error_set",
                          "returning int ! A from a task declared to return "
                          "int ! A | B"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_bare_return_value_mismatch",
                          "returning int ! A from a task declared to return "
                          "str ! A"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_generic_error_half",
                          "the error half of '!' cannot name the generic error "
                          "struct 'E': a fallible result keeps no type "
                          "argument"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_generic_error_in_a_list",
                          "the error half of '!' cannot name the generic error "
                          "struct 'E'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_nonerror_in_list",
                          "the error half of '!' names 'error struct' types; "
                          "P is not one"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_match_missing_arm",
                          "matching a fallible result (int ! A | B) must "
                          "handle every error type; 'B' has no UNCONDITIONAL "
                          "arm"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_wrong_fail_type",
                          "failing with B, which is not in this task's error "
                          "set (A)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_return_in_defer",
                          "'return' inside a defer body: a defer runs AT an "
                          "exit, so it cannot introduce one"));
    /* Backlog #56, the same circularity on the loop-control edges. Unbanned it
     * CRASHED the compiler (C-stack overflow: the break's exit-defer range
     * still held the defer being emitted, so it re-emitted itself) rather than
     * miscompiling, which is why this is a checker rule and not an emitter
     * guard — "which loop does this break target" has no stable answer for a
     * body emitted at every exit edge of its scope. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "break_in_defer",
                          "'break' inside a defer body: a defer runs AT an "
                          "exit, so it cannot introduce one"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "continue_in_defer",
                          "'continue' inside a defer body: a defer runs AT "
                          "an exit, so it cannot introduce one"));
    /* The NEGATIVE half: the rule keys on the loop depth at defer-body entry,
     * not on in_defer alone, so a loop the body opens ITSELF still works. A
     * ban written on in_defer alone would reject this legal program. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "break_in_defer_own_loop_ok"));
    /* Fallible spawn is LIVE (misfit #3 slice 1): the old boundary fence
     * is gone, and the case now pins that the awaited UNION does not
     * narrow into a bare slot — the ordinary handling rule at the new
     * boundary. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_spawn_fallible",
                          "cannot assign int ! E to 'n' of type int"));
    /* Generic-fallible is a PARSER fence (total; fires before the clone
     * machinery could say "returning T") — pinned in test_lang_parser. */
    /* Review blocker B3: a GUARDED error arm does not cover its variant (a
     * failed guard would fall through to a capture typed at the OK type). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_guarded_not_covering",
                          "matching a fallible result (int ! E1) must handle "
                          "every error type; 'E1' has no UNCONDITIONAL arm"));
    /* A literal FIELD (`case E1(0):`) takes some E1 values only, so it does
     * not cover the variant either; a total arm beside it does. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_literal_field_not_covering",
                          "matching a fallible result (int ! E1) must handle "
                          "every error type; 'E1' has no UNCONDITIONAL arm"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "eu_literal_field_with_total_arm_ok"));
    /* DEC-1039-1: an or of error variants covers each of them; a guard or a
     * literal field takes the cover away as for one variant, and an or that
     * mixes in an ok value is refused. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "eu_or_of_variants_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_or_guarded_not_covering",
                          "every error type; 'A' has no UNCONDITIONAL arm"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_or_literal_field_not_covering",
                          "every error type; 'B' has no UNCONDITIONAL arm"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_or_mixes_ok_and_error",
                          "an or-pattern over a fallible result (P ! A) "
                          "names only error types or only ok values, not "
                          "both"));
    /* Review blocker B5: `!` inside a lambda would return from the LAMBDA. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_lambda_bang",
                          "'!' inside a lambda: it would return from the "
                          "LAMBDA, not the enclosing task (handle the error "
                          "with 'match')"));
    /* gitea #291: `!` inside a parameter/field DEFAULT VALUE — ONE dedicated
     * diagnostic, identical whether the enclosing task is fallible or not
     * (a default has no call site to propagate an error TO; the fallible-
     * context test never gets a chance to run). Position pins for each of
     * these live in test_tc_default_bang_positions below. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_default_bang_param_fallible",
                          "'!' inside a default value: it has no caller to "
                          "propagate the error to (handle the error with "
                          "'match', or make it required)"));
    /* Same diagnostic, same wording — the enclosing task here is NOT
     * fallible, which is exactly the case the checker used to let through
     * (tc->cur_ret still names the enclosing task's return while a default
     * is checked, so without the in_default flag this shape would have
     * silently passed the checker and hit only the codegen gate's belt). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_default_bang_param_nonfallible",
                          "'!' inside a default value: it has no caller to "
                          "propagate the error to (handle the error with "
                          "'match', or make it required)"));
    /* Nested inside a CALL ARGUMENT inside the default — the flag must
     * survive the recursive check_expr walk, not just a bare TRYPROP root. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_default_bang_nested_call",
                          "'!' inside a default value: it has no caller to "
                          "propagate the error to (handle the error with "
                          "'match', or make it required)"));
    /* A struct FIELD default, not a parameter — check_field_defaults' own
     * in_default window. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_default_bang_field",
                          "'!' inside a default value: it has no caller to "
                          "propagate the error to (handle the error with "
                          "'match', or make it required)"));
    /* A method parameter's default, as a task's (gitea #2072). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_default_bang_method_param",
                          "'!' inside a default value: it has no caller to "
                          "propagate the error to (handle the error with "
                          "'match', or make it required)"));
    /* Nested inside an F-STRING inside the default — the f-string's own
     * sub-lex/stamp_position must not hide it, and must not misreport WHERE.
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "eu_default_bang_fstring",
                          "'!' inside a default value: it has no caller to "
                          "propagate the error to (handle the error with "
                          "'match', or make it required)"));
    /* Two accepted controls: a fallible call handled with 'match' OUTSIDE a
     * default is unaffected, and an ordinary (non-'!') default keeps
     * working. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "eu_default_bang_ok_match"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "eu_default_bang_ok_plain_default"));
    /* The ambient-IoError name reservation: a user struct named IoError
     * collides with the synthesized builtin error type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "ioerror_reserved",
                          "'IoError' is a builtin error type"));
    /* The conversions' ambient twin + the two conversion fences: a
     * never-parsing LITERAL is a compile error (literal decidability),
     * and `!` on an infallible overload is a plain-int type error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "valueerror_reserved",
                          "'ValueError' is a builtin error type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "conv_literal_never_parses",
                                            "int(\"nope\") can never parse"));
    /* DEC-533-5: the literal verdict is the runtime's Python grammar -- a
     * hex float is rejected, surrounding whitespace is accepted. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "conv_literal_hex_float",
                          "float(\"0x1p3\") can never parse"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "conv_literal_surrounding_ws_ok"));
    /* gitea #614: int()/round() of a CONSTANT float no int64 holds is a
     * compile error with the runtime fault's wording (the literal-decidable
     * twin of int("nope")), in a const initializer and in a body, through
     * unary minus, at the exclusive 2^63 bound; in-range constants and a
     * user task named `round` are untouched. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "f2i_const_int_1e19",
                          "int() of a constant: float does not fit an int "
                          "(nan, inf or out of range)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "f2i_const_round_neg",
                          "round() of a constant: float does not fit an int "
                          "(nan, inf or out of range)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "f2i_const_int_2p63",
                          "int() of a constant: float does not fit an int "
                          "(nan, inf or out of range)"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "f2i_const_in_range_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "f2i_const_user_round_ok"));
    /* Misfit #2 slice 2 LIFTED the generator-defer fence (the gen walker
     * is a defer scope; exhaustion edges emit armed defers; unhandled
     * yield-bearing shapes decline loudly, never drop silently) — both
     * forms now CHECK clean. Runtime order is pinned by the codegen
     * parity case gen_defer_order. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "defer_in_generator_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "defer_in_generator_method_ok"));
    /* The with-defer fence LIFTED with the re-desugar (the close is a
     * block defer; the TRY that carried the fence is no longer minted).
     * Runtime order pinned by codegen's with_defer_order. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "defer_in_with_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "conv_infallible_bang",
                          "'!' propagates a fallible result, but the "
                          "expression is int (not 'T ! E')"));
}

/* gitea #291: the message-only pins above (test_tc_errunion_rejections) prove
 * WHICH rule rejects each shape; this pins WHERE — the diagnostic must land
 * on the `!` node itself, not on the enclosing default/param/field, exactly
 * as the pre-existing in_defer/in_lambda diagnostics do. No loader needed
 * (none of these cases import anything), so tc_case_diags (plain lex+parse)
 * rather than tc_case_loaded_diags. */
static void
test_tc_default_bang_positions(void)
{
    velo_lang_diag_list_t diags;

    /* `task uses_default(n: int = might_fail() !) -> int ! E:` — the `!`
     * sits right after `might_fail() `, col 41. Fallible enclosing task. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "eu_default_bang_param_fallible",
                                        &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(9, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(41, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* Identical source shape, non-fallible enclosing task — SAME position,
     * SAME message (the point of the ruling: no dependence on fallibility).
     */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "eu_default_bang_param_nonfallible",
                                        &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(9, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(41, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* `task uses_default(n: int = wrap(might_fail() !)) -> int:` — nested
     * inside `wrap(...)`'s call argument, col 46. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "eu_default_bang_nested_call", &diags,
                                        NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(13, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(46, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* `    x: int = might_fail() !` (a struct FIELD default), col 27. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_diags("typecheck", "eu_default_bang_field", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(11, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(27, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* `task uses_default(s: str = f"{might_fail() !}") -> int:` — nested
     * inside an F-STRING hole; stamp_position must report the REAL source
     * position (col 28), not line 1 of the f-string's synthesized sub-lex
     * buffer. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_diags("typecheck", "eu_default_bang_fstring", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(9, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(28, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* gitea #291 review Nit: `!` inside a LAMBDA a default constructs
     * fires the default diagnostic, not the lambda one — in_default is
     * never cleared while descending into a nested lambda body, and is
     * tested first in the TRYPROP switch (see that switch's own comment
     * on why this ordering is deliberate rather than incidental). */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_diags("typecheck", "eu_default_bang_lambda", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(9, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(56, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* A method parameter's default: the diagnostic at its '!' (col 42). */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "eu_default_bang_method_param", &diags,
                                        NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(12, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(42, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);

    /* gitea #291 review Blocker: an OMITTED argument re-checks the
     * callee's default a SECOND time at the CALL SITE
     * (check_task_sig_call_bind_arg), under the CALLER's tc state -- not
     * just once, inside the callee's own check_task. `main` here is
     * declared (and therefore CHECKED, Pass 2 walking program->items in
     * source order) BEFORE `uses_default`, so this exercises exactly the
     * site the review found unguarded: without in_default also covering
     * it, this call-site re-check ran first, under main's own
     * (non-fallible) context, and printed the OLD, context-dependent
     * message -- pointing at the default's position while actually
     * describing main's return type. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_diags("typecheck", "eu_default_bang_omitted_arg_forward_ref",
                      &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'!' inside a default value"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(16, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(41, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #788: `slot += v` / `slot -= v` whose sum the slot cannot hold (a
 * float into an int slot, the int sum into a bool slot) is refused with the
 * message the equivalent plain store gets, per operator and per store kind;
 * before, the checker accepted it, the VM's Debug kind walk aborted and
 * native truncated. The last row pins every sum that FITS staying legal. */
static void
test_aug_assign_sum_must_fit_slot(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"aug_add_float_into_int_local",
         "cannot assign float to 'x' of type int"},
        {"aug_sub_float_into_int_local",
         "cannot assign float to 'x' of type int"},
        {"aug_add_int_into_bool_local",
         "cannot assign int to 'x' of type bool"},
        {"aug_sub_int_into_bool_local",
         "cannot assign int to 'x' of type bool"},
        {"aug_add_float_into_int_field",
         "cannot assign float to a field of type int"},
        {"aug_sub_float_into_int_field",
         "cannot assign float to a field of type int"},
        {"aug_add_float_into_int_list", "cannot assign float to a list of int"},
        {"aug_sub_float_into_int_list", "cannot assign float to a list of int"},
        {"aug_add_float_into_int_dict",
         "cannot assign float to a dict of int values"},
        {"aug_sub_float_into_int_dict",
         "cannot assign float to a dict of int values"},
        {"aug_add_float_into_int_array",
         "cannot store float into Array[I64] (its elements widen to int)"},
        {"aug_sub_float_into_int_array",
         "cannot store float into Array[I64] (its elements widen to int)"},
    };
    /* No row may carry the old inferred-local hint (#810 removed it). */
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg_without("typecheck", rows[i].name, rows[i].want,
                                      "keeps the target's type"),
            rows[i].name);
    }
    /* gitea #810: an INFERRED local rebinds like its plain form. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "aug_add_float_into_inferred_local"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "aug_sub_float_into_inferred_local"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "aug_inferred_rebind_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "aug_inferred_probe_symtab_grow"));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "aug_inferred_rebind_stays_float",
                          "cannot assign float to 'i' of type int"),
        "after the rebind the name is a float: an int slot cannot take it");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "aug_numeric_widening_ok"));
}

/* gitea #529: an irrefutable single tuple-pattern arm is total. */
static void
test_typecheck_tuple_pattern_irrefutable(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_tuple_irrefutable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_tuple_literal_refutable",
                          "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_list_pattern_refutable",
                          "can reach the end of its body"));
    /* gitea #835: an or-pattern with an all-wildcard alternative is total. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_return_or_wildcard_alt"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_or_wildcard_alt_nested"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_or_no_wildcard_alt",
                          "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_or_wildcard_alt_guarded",
                          "can reach the end of its body"));
}

/* Struct-pattern alternatives (gitea #1011): admitted when they bind
 * nothing; a binding one, an impossible struct per alternative, and the
 * totality boundary (every sum variant named is still not total: a None sum
 * falls through). */
static void
test_tc_or_pattern_struct_alts(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "or_pattern_struct_alt_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_struct_alt_binding_rejected",
                          "this or-pattern alternative does not bind 'x', "
                          "which the first alternative binds"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "or_pattern_struct_alt_impossible_rejected",
                          "struct pattern 'Q' can never match a value of "
                          "type P"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_or_struct_variants_not_total",
                          "can reach the end of its body"));
}

/* Or-pattern alternatives may bind (gitea #1010): the same names in every
 * alternative, each at one type; a missing or extra name, a conflicting
 * type and a refinement alternative are refused, each diagnostic naming the
 * name or the types. */
static void
test_tc_or_pattern_binds(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "or_pattern_bind_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_bind_extra_rejected",
                          "this or-pattern alternative binds 'y', which the "
                          "first alternative does not"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_bind_type_rejected",
                          "'v' is int in the first or-pattern alternative but "
                          "str in this one"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_bind_refine_rejected",
                          "an or-pattern alternative cannot hold an `as` "
                          "pattern"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "or_pattern_bind_definite"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "or_pattern_bare_name_alts_rejected",
                          "an or-pattern alternative cannot be a bare name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "or_pattern_bare_name_alts_position_rejected",
                          "an or-pattern alternative cannot be a bare name"));
}

/* This slice's scope boundary (gitea #68 S2): an enum method has no owning
 * task/region/scheduler infrastructure, so a GENERATOR method is refused. */
static void
test_tc_enum_method_generator_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_enum_method_generator_rejected",
                          "may not be a generator"));
}

/* gitea #834: a literal pattern over a container subject is a checker error,
 * not a VM fault ('literal pattern with no static type'). */
static void
test_tc_literal_pattern_container_subject(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "literal_pattern_tuple_subject",
            "a literal pattern cannot match a Tuple[int, int] subject"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "literal_pattern_list_subject",
            "a literal pattern cannot match a List[int] subject"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "literal_pattern_array_chan_range_subject",
                          "a literal pattern cannot match a"));
}

/* `==` on a sum (gitea #1663): a sum whose variants mix an `__eq__` and
 * none is refused at `==`, `!=`, a variant operand and a derived `__eq__`'s
 * sum field; `== None` and an all-`__eq__` sum (with `in`) are accepted. */
static void
test_tc_sum_eq_forms(void)
{
    static const char *const mixed =
        "some of its variants declare __eq__ and some do not; give every "
        "variant one (@derive[eq]) or none (identity)";
    static const char *const rejected[] = {
        "sum_eq_mixed_rejected",
        "sum_ne_mixed_rejected",
        "sum_eq_mixed_variant_rejected",
        "sum_eq_mixed_derived_field_rejected",
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rejected[i], mixed), rejected[i]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "sum_in_list_mixed_rejected",
                           "'in' on a list of Pet is not supported yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "in_list_struct_without_eq_rejected",
                           "'in' on a list of P is not supported yet"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "in_list_by_value_eq_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "sum_eq_mixed_none_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "sum_eq_structural_accepted"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_sum_eq_forms);
    RUN_TEST(test_tc_sum);
    RUN_TEST(test_tc_protocol);
    RUN_TEST(test_tc_struct_pattern_other_struct);
    RUN_TEST(test_tc_or_pattern_tuple);
    RUN_TEST(test_tc_or_pattern_struct_alts);
    RUN_TEST(test_tc_or_pattern_binds);
    RUN_TEST(test_tc_enum);
    RUN_TEST(test_tc_match);
    RUN_TEST(test_tc_dunder_protocol);
    RUN_TEST(test_tc_arity_mismatch);
    RUN_TEST(test_tc_float_of_enum_rejected);
    RUN_TEST(test_tc_enum_method_generator_rejected);
    RUN_TEST(test_tc_errunion_ok);
    RUN_TEST(test_tc_errunion_rejections);
    RUN_TEST(test_tc_default_bang_positions);
    RUN_TEST(test_aug_assign_sum_must_fit_slot);
    RUN_TEST(test_typecheck_tuple_pattern_irrefutable);
    RUN_TEST(test_tc_literal_pattern_container_subject);
    return UNITY_END();
}
