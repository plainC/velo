/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_strings_scalars_consts.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * strings, scalars, conversions, f-strings, constants and math.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/strings_scalars_consts.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_reachable_as_calls */
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h"

#include "lang_typecheck_harness.h"
#include "test_helpers.h"   /* velo_open_memstream */
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load: a case that imports */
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
test_tc_module_docstring_required(void)
{
    /* A module must open with a string-literal docstring; missing -> error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_raw("task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_raw("\"\"\"A module.\"\"\"\n"
               "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
}

/* ---- well-typed programs pass ------------------------------------------- */

void
test_tc_scalars_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "scalars_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "scalars_ok_2"));
}

void
test_tc_int_widens_to_float(void)
{
    /* int is assignable to float (numeric widening). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "int_widens_to_float_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "int_widens_to_float_2"));
}

/* ---- strings ------------------------------------------------------------ */

void
test_tc_string_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "string_ok_1"));
    /* A str parameter + returning a str from a called task (intra-run). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "string_ok_2"));
}

void
test_tc_string_functions_ok(void)
{
    /* Return types flow through the METHOD form: s.upper()/.strip()/.replace()
     * -> str, s.find() -> int, s.startswith() -> bool (chr/ord stay free); s[i]
     * -> str. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "string_functions_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "string_functions_ok_2"));
}

void
test_tc_error_string_functions(void)
{
    /* A string method has no free spelling (`find(s, x)` is rejected — call
     * `s.find(x)`); it does not apply to a non-str receiver (`n.find(x)` on an
     * int); and s[i] needs a str/list. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_functions_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_functions_2"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_functions_3"));
    /* str has methods now, so an unknown one is a distinct "str has no method"
     * error (not the old "requires a struct or protocol"). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_str_no_method"));
}

void
test_tc_error_string_plus_number(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_plus_number"));
}

void
test_tc_error_string_arithmetic(void)
{
    /* `-`/`*` are not defined for strings (ordering `<`/`<=`/… now is — see
     * string_ordering_ok). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_arithmetic_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_arithmetic_2"));
}

/* ---- conversions + f-strings -------------------------------------------- */

void
test_tc_conversions_ok(void)
{
    /* str()/int()/float() over scalars, and str(None); the result type flows.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "conversions_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "conversions_ok_2"));
}

void
test_tc_error_convert_aggregate(void)
{
    /* No tuple/future has a scalar conversion (a List, Set, Dict or Tuple
     * renders as print does through str()). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_convert_aggregate_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_convert_aggregate_2"));
}

void
test_tc_math_module_ok(void)
{
    /* math is a MODULE now, so these must go through the loader — a direct
     * parse resolves no import. Return types flow across the bridge just as
     * they did off the native rows: sqrt/sin -> float (and an int argument
     * widens), math's floor -> int, and the builtins that stayed compose with
     * them — abs preserves the numeric kind, min/max are int when all args are.
     * pi is a float, and still a builtin: a module cannot export a constant. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "math_module_ok_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "math_module_ok_2"));
}

void
test_tc_const_aggregates(void)
{
    /* An aggregate literal of constant elements is a constant value: the
     * fold clones the literal into each use, so reads (in / len / index /
     * iterate / pass-as-param) behave exactly as writing the literal there.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "const_aggregate_ok"));
    /* A mut local shadowing the const is a real binding — mutable as ever. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "const_aggregate_shadow_ok"));
    /* Mutation THROUGH the const name is rejected pre-fold: a use is a fresh
     * value, so the write could only touch a throwaway copy. Both the method
     * form and element assignment. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_const_aggregate_mutation"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_const_aggregate_index_set"));
    /* Every element must itself be a constant expression. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_const_aggregate_nonconst_elem"));
}

void
test_tc_const_aggregate_module_qualified(void)
{
    /* `import tbl; tbl.KW.add(...)`: the mutation guard must root the chain
     * at the module-qualified const rather than descend to the module IDENT
     * (which no const_lookup knows) — the review probe that found the gap.
     * Needs a real second module, so its fixture is written beside the temp
     * case the same way velo_case_load_src writes the case itself. */
    const char *mod = "\"\"\"m\"\"\"\n\nconst KW: Set[str] = {\"a\", \"b\"}\n";
    FILE *fm = fopen("velo_tc_tbl.velo", "wb");
    TEST_ASSERT_NOT_NULL(fm);
    fwrite(mod, 1, strlen(mod), fm);
    fclose(fm);
    /* The read path: a module-qualified aggregate const folds like any. */
    const char *ok =
        "\"\"\"m\"\"\"\n\nimport velo_tc_tbl\n\ntask main() -> int:\n"
        "    \"\"\"d\"\"\"\n    return len(velo_tc_tbl.KW)\n";
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc =
        velo_case_load_src(ok, "modqual_const_ok", &loaded, NULL);
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_typecheck(loaded.merged, NULL);
    }
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    /* The mutation path: rejected exactly like the bare-name form. */
    const char *bad =
        "\"\"\"m\"\"\"\n\nimport velo_tc_tbl\n\ntask main() -> int:\n"
        "    \"\"\"d\"\"\"\n    velo_tc_tbl.KW.add(\"c\")\n"
        "    return len(velo_tc_tbl.KW)\n";
    velo_lang_loaded_t loaded2 = {0};
    rc = velo_case_load_src(bad, "modqual_const_mut", &loaded2, NULL);
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_typecheck(loaded2.merged, NULL);
    }
    velo_lang_loaded_free(&loaded2);
    (void)remove("velo_tc_tbl.velo");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
}

void
test_tc_const_decl(void)
{
    /* A const's type flows to its uses exactly as a literal's would — it IS
     * that literal by the time anything downstream looks. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "const_ok_1"));
    /* And the folded literal is checked in its use's context, so the ordinary
     * int->float widening applies to it too. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "const_widens_to_float"));
    /* The value must match the declared type. Reported once, against the
     * DECLARATION — not once per use, pointing at the user's line for a mistake
     * that is not there. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_const_type_mismatch"));
    /* A const's value is a constant EXPRESSION now — arithmetic over literals
     * and over other consts folds and type-checks like the literal it becomes.
     * `-N - 1` is the int-min shape the `limits` module needs. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "const_expr_ok"));
    /* But CONSTANT: require_const_expr rejects a call in the value, before the
     * fold could clone it into each use and run it per reference. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_const_not_constant"));
    /* REVERSED 2026-07-24 (const aggregates, dream-study D3b): a container
     * literal of constant elements IS constant now — folded per use as the
     * literal, the per-use construction being the documented cost model
     * ("bind to a local outside hot loops"). This assertion pinned the old
     * rejection; it now pins the acceptance, and test_tc_const_aggregates
     * pins the semantics (reads, shadowing, mutation rejection). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "const_container_ok"));
    /* The `limits` stdlib module is pure velo (no FFI), so it type-checks
     * through the loader on every build config — int_min is a const-expression.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "limits_module_ok"));
    /* math.inf / math.nan are float consts built from float("inf")/float("nan")
     * — a type-conversion builtin over a constant, which require_const_expr
     * permits. Typing `math` needs no libffi. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "math_inf_nan_ok"));
    /* The `regex` module type-checks through the loader: `@native` rows over
     * velo's NFA engine, checked against their registry rows. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "regex_module_ok"));
    /* The `datetime` module type-checks through the loader: a DateTime struct
     * with methods (timestamp/isoformat/weekday) + a host-@extern now(). The
     * calendar core is pure velo; typing needs no libffi. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "datetime_module_ok"));
    /* The pure-velo `sort` module: a generic `sorted[T]` over list[int] and
     * list[str]. FFI-free, every config. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "sort_module_ok"));
    /* String ordering `< <= > >=` is accepted (byte-lexicographic) between
     * two strings, chained too; a mixed str/int is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "string_ordering_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_string_int_ordering"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "chained_string_ordering_ok"));
    /* The `char` type: a first-class param/return with char()/int()/str() and
     * code-point comparison; but DISTINCT from int (char == int errors), not a
     * number (char + char errors), and not ordered against a str. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "char_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_char_eq_int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_char_arithmetic"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_char_lt_str"));
    /* s.chars() -> list[char]: the element is a char (distinct from int); the
     * method-only free form chars(s) is rejected. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "char_literal_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_char_literal_eq_int"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "chars_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_chars_free"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_chars_elem_int"));
    /* s.split(sep) / s.splitlines() -> List[str] (gitea #55 S2/DEC-HTTP-8):
     * both are METHODS (the free form is rejected, like chars/join), and a
     * LITERAL empty separator is a compile error (the checker can see it) —
     * a non-literal one is left to the runtime fault instead, pinned by
     * native_split_dynamic_empty_sep_faults in the codegen group. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "split_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_split_free"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_splitlines_free"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_split_empty_literal_sep",
                                            "separator must not be empty"));
    /* replace() takes split()'s empty-pattern rule (DEC-533-7): a literal
     * empty old string is a compile error; the runtime half is
     * strings_edges_replace_empty_faults in the codegen group. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_replace_empty_literal_old",
                          "replace()'s old string must not be empty"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_replace_empty_const_old",
                          "replace()'s old string must not be empty"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_split_sep_wrong_type",
                                            "separator must be a str"));
    /* The __lt__/__le__ ordering dunder: a struct that defines __lt__ is
     * orderable (`<` and the reflected `>`); one without it is not; and __lt__
     * must return bool (the enforced dunder signature). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "struct_ordering_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_struct_no_lt"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_lt_bad_return"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_lt_bad_arity"));
    /* The pure-velo `bits` module type-checks through the loader: unsigned
     * shift/compare/rotate helpers. FFI-free, every config. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "bits_module_ok"));
    /* The pure-velo `random` module type-checks through the loader: a seeded
     * Random and its methods (next/randint/random). It imports `bits`, so this
     * also covers a stdlib module importing another. FFI-free, every config. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "random_module_ok"));
    /* random.choices: a generic task over the population and the weights; a
     * weights List of anything but int or float is refused by name, and a
     * draw needs a `mut` generator. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "random_choices_ok"));
    /* An imported generic nothing instantiates is library code, not an
     * error (the main module's own still is). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "imported_generic_unused_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_random_choices_str_weights",
                           "'_weights_must_be_int_or_float' expects "
                           "List[float], got List[str]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_random_choices_immutable_generator",
                           "cannot pass 'r' to `mut` parameter 'r'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_random_choices_result_type",
                           "cannot assign List[int] to 'xs' of type "
                           "List[str]"));
    /* The conversion allowance matches the callee by NAME but rejects a
     * user-shadowed one: `float`/`int`/`str` are not reserved, so a user `task
     * float` takes over the call, and `float(...)` in a const is then a task
     * call — not constant. Rejected. (The shadow test is `sig_lookup`, so the
     * const check must run after task sigs are collected, or `float` would
     * still look like the builtin here.) */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_const_shadowed_conv"));
    /* gitea #1680: a const holds no function, so a const named like a
     * builtin never stands in for it as a task would; and a bare call of a
     * const's name reaches the const, as it would a local of that name. The
     * recording checker, which both backends run. */
    static const char *const holds_func[] = {"error_const_holds_task",
                                             "error_const_holds_task_list"};
    for (size_t i = 0; i < sizeof holds_func / sizeof holds_func[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", holds_func[i],
                              "a const's value must be a compile-time "
                              "constant expression: a function is not one"),
            holds_func[i]);
    }
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_const_called_like_builtin",
                                            "'len' is not a function"));

    /* One meaning per name in a module: a const may not share its name with a
     * task or struct (x() would fail "not a function" and a bare x
     * would read the const). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_const_shares_task_name",
                          "'x' is already declared as a task; a const cannot "
                          "share its name"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_const_shares_struct_name",
                          "'P' is already declared as a struct; a const "
                          "cannot share its name"));

    /* A const in a PATTERN reads as a comparison and is not one: a bare name
     * there captures, so it would bind a fresh local and match anything — the
     * one position a const reference is not folded, since a pattern's name
     * never reaches the IDENT arm. It answered 1 for `x = 99` before this was
     * rejected: a silent wrong answer on BOTH backends, not a parity bug. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_const_in_pattern"));
    /* And the guard the diagnostic suggests must actually work — a message
     * naming a fix that does not compile is worse than none. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "const_in_pattern_guard_ok"));
}

void
test_tc_error_math_bool_arg(void)
{
    /* math is velo code over the bridge now, so its sqrt is an ordinary task
     * and its `x: float` parameter obeys the language's assignability, which
     * widens int->float and NOTHING else — `sqrt(2)` is fine (math_module_ok_1)
     * but `sqrt(true)` is not. The retired native sqrt took it, because the
     * native table's VELO_NAT_ARG_NUMBER has its own, looser rule that counts a
     * bool as 0/1 (abs/min/max/round still do — see bool_is_int_5). Pinned
     * because it is a deliberate narrowing, not an oversight. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded("typecheck", "error_math_bool_arg"));
}

void
test_tc_fstring_ok(void)
{
    /* An f-string type-checks as str, and its holes are checked expressions. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "fstring_ok_1"));
    /* A hole referencing an unbound name is a name error through the desugar.
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case("typecheck", "fstring_ok_2"));
}

void
test_tc_format_spec_ok(void)
{
    /* format(value, spec) -> str, and a `{expr:spec}` f-string hole desugars
     * through it — gitea #64 slice 1. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "format_spec_ok"));
    /* The slice-2 type set (radix/scientific) type-checks the same way — the
     * checker's arg-kind rule (VELO_NAT_ARG_FORMAT_SPEC) doesn't vary per
     * type letter, only formatlang.c's RUNTIME legality does. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "format_spec_radix_ok"));
    /* Self-documenting `{x=}` (gitea #64 slice 2) type-checks as a plain
     * str() desugar — nothing new for the checker to see. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "fstring_self_doc_ok"));
}

void
test_tc_error_format_bad_arg_type(void)
{
    /* VELO_NAT_ARG_FORMAT_SPEC's two positional constraints: arg 0 (the
     * value) must be int/float/str, arg 1 (the spec) must be a str. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_format_bad_value_type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_format_bad_spec_type"));
    /* DEC-533-6: a LITERAL spec is decided at compile time by the render's
     * own legality check (velo_lang_format_spec_ok), with its message; a
     * runtime spec still faults at the call (parity's format_bad_spec). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_format_literal_spec_fstring",
                          "format(): unrecognized characters in the spec "
                          "(the spec \"+q\" is a literal"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_format_literal_spec_kind",
                          "format(): type 'd' requires an int value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "format_literal_spec_runtime_ok"));
}

/* ---- type errors (VELO_ERROR_LANG_TYPE) --------------------------------- */

void
test_tc_float_not_assignable_to_int(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "float_not_assignable_to_int"));
}

void
test_tc_truthy_condition(void)
{
    /* TRUTHINESS IS REMOVED (misfit #5): a non-bool condition is an error
     * carrying the suggested predicate for its type. These four cases are
     * the removal's checker pins — int, int-while, list, and `not str`. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "truthy_condition_1", "x != 0"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "truthy_condition_2",
                                            "'while' condition must be a "
                                            "bool"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "truthy_condition_3", "len(x) > 0"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "truthy_condition_4",
                                            "'not' operand must be a bool"));
}

void
test_tc_bool_is_int(void)
{
    /* Python bool-is-int: a bool is usable in arithmetic/comparison/bitwise,
     * and `true + true` is int, `-true` is int, `true & 3` is int. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "bool_is_int_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "bool_is_int_2"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "bool_is_int_3"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "bool_is_int_4"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "bool_is_int_5"));
}

void
test_tc_logical_value_returning(void)
{
    /* `and`/`or`/`not` are BOOL-only, bool-returning (the truthiness
     * removal): every non-bool operand is an error naming the operator.
     * The old value-returning join — and the `a or default` idiom — is
     * gone; case _5 (once "the join is not an int") now fails one step
     * earlier, on the operand itself. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "logical_value_returning_1",
                          "'and'/'or' operand must be a bool"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "logical_value_returning_2",
                                            "'not' operand must be a bool"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "logical_value_returning_3",
                          "'and'/'or' operand must be a bool"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "logical_value_returning_4",
                          "'and'/'or' operand must be a bool"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "logical_value_returning_5",
                          "'and'/'or' operand must be a bool"));
}

/* A task/method should open with a string-literal docstring, but an
 * undocumented one is a NOTE (a lint) — the program still type-checks and runs.
 */
void
test_tc_docstring_missing_is_a_note(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "docstring_missing_1", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    velo_lang_diag_list_destroy(&diags);

    /* A documented task raises nothing at all. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "docstring_missing_2", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);

    /* Applies to every task, not just the entry — here the helper. Exactly one
     * note: the return-inference pre-pass re-checks an unannotated body once
     * per fixpoint round, and must not re-raise the lint each time. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "docstring_missing_3", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    velo_lang_diag_list_destroy(&diags);

    /* And to a struct's methods. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "docstring_missing_method", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    velo_lang_diag_list_destroy(&diags);
}

/* A bare string statement does nothing — it computes a value and throws it
 * away. The parser has already lifted the docstring out of the body, so a
 * string left standing in it is dead, and is nearly always prose that drifted
 * out of a docstring (adjacent bare strings do NOT concatenate; a `"""…"""`
 * docstring holds its own continuation lines). A note — and it is what catches
 * the trap a mis-placed docstring used to fall into silently. */
void
test_tc_bare_string_statement_is_a_note(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "bare_string_statement", &diags, NULL));
    /* One per dead string; the docstring itself is lifted and does not count.
     */
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    for (size_t i = 0; i < diags.count; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[i].severity);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[i].msg, "does nothing"),
                                     diags.items[i].msg);
        /* …and the message says what to do about it. */
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[i].msg, "docstring"),
                                     diags.items[i].msg);
    }
    velo_lang_diag_list_destroy(&diags);

    /* A docstring, and a string used as a VALUE, raise nothing. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "bare_string_statement_none", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);

    /* The lint reaches a NESTED block and a struct METHOD body, not just the
     * top level of a task. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_diags("typecheck", "bare_string_statement_nested",
                                    &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(3, diags.count); /* method, if, while */
    velo_lang_diag_list_destroy(&diags);

    /* `pass` is the DELIBERATE no-op — the language has no empty block, so
     * without it a placeholder had to be a dead literal. It is never a note. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "pass_is_not_dead", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);

    /* Exactly ONE note in an UNANNOTATED task: the return-inference pre-pass
     * re-checks its body once per fixpoint round, and the lint must not be
     * raised again on each (the tc_note `quiet` guard). */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_diags("typecheck",
                                        "bare_string_statement_unannotated",
                                        &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    velo_lang_diag_list_destroy(&diags);
}

/* A hole-less f-string desugars to a plain STRING, so it reaches the
 * dead-string lint looking exactly like a written literal. It IS dead — but its
 * advice must differ: an f-string can never BE a docstring (a docstring is
 * never evaluated, so there is nothing to interpolate), and telling its author
 * to fold it into one would send them into a hard parse error. A hole-FUL
 * f-string is NOT dead — it evaluates each hole — and is not flagged. */
void
test_tc_dead_fstring_statement(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "bare_fstring_statement", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[0].msg, "f-string"),
                                 diags.items[0].msg);
    /* …and NOT the impossible advice. */
    TEST_ASSERT_NULL_MESSAGE(strstr(diags.items[0].msg, "fold it into"),
                             diags.items[0].msg);
    /* The SOURCE position (line 5), not the desugar sub-lex's (line 1). */
    TEST_ASSERT_EQUAL_UINT32(5, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);

    /* A hole-ful f-string evaluates its holes, so it is not dead. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "live_fstring_statement", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* An f-string is desugared through a sub-token-list, so every node in the tree
 * used to carry that synthesized buffer's position — an error inside a HOLE
 * reported itself against line 1 of the file. The whole subtree is now stamped
 * with the f-string's real position (parse_fstring/stamp_position). */
void
test_tc_fstring_hole_error_names_its_line(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_diags("typecheck", "fstring_hole_position", &diags, NULL));
    /* The error is in the list, at the f-string's line — NOT line 1. */
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[0].msg, "nope"),
                                 diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(5, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
}

/* --notes-as-errors turns the same lint into a rejection, with the note's own
 * error code. */
void
test_tc_docstring_note_promoted(void)
{
    const velo_lang_diag_policy_t promote = {.notes_as_errors = true};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_diags("typecheck", "docstring_missing_1", &diags, &promote));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    /* The note is stored as raised; only its *reported* severity is promoted.
     */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR,
                          velo_lang_diag_severity(&diags.items[0], &promote));
    velo_lang_diag_list_destroy(&diags);

    /* Promoting warnings does not promote notes. */
    const velo_lang_diag_policy_t warn_only = {.warnings_as_errors = true};
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "docstring_missing_1", &diags, &warn_only));
    velo_lang_diag_list_destroy(&diags);
}

/* Backlog #29: xs.pop() / s.remove(x) are METHODS — the free spelling is
 * rejected naming the method; wrong receivers and arities error; pop's
 * result carries the element type. */
static void
test_tc_pop_remove_methods(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    mut xs: List[str] = [\"a\"]\n"
                                           "    s: str = xs.pop()\n"
                                           "    print(s)\n"
                                           "    mut t: Set[int] = {1}\n"
                                           "    t.remove(1)\n"
                                           "    return len(t)\n"));
    /* The free spellings are method-only. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    mut xs: List[int] = [1]\n"
                             "    print(pop(xs))\n"
                             "    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut t: Set[int] = {1}\n"
                                                   "    remove(t, 1)\n"
                                                   "    return 0\n"));
    /* Wrong receiver / arity / element type. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut t: Set[int] = {1}\n"
                                                   "    print(t.pop(1))\n"
                                                   "    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    mut xs: List[int] = [1]\n"
                             "    print(xs.pop(1, 2))\n"
                             "    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut t: Set[int] = {1}\n"
                                                   "    t.remove(\"x\")\n"
                                                   "    return 0\n"));
    /* An immutable receiver may not shrink. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    xs: List[int] = [1]\n"
                                                   "    print(xs.pop())\n"
                                                   "    return 0\n"));
}

static void
test_tc_chr_char_int_only(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_chr_float_rejected",
                          "chr() cannot take float — it takes an int; convert "
                          "with int(x)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_char_float_rejected",
                          "char() cannot take float — it takes an int; "
                          "convert with int(x)"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_chr_bool_rejected",
                                            "chr() cannot take bool"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "chr_char_int_ok"));
}

/* A str classification method (isdigit/isalpha/…) is method-only, like the
 * other str methods: a bare free call is rejected, pinned by message so the
 * "call it on a str" hint is not lost. */
static void
test_tc_str_classification_free_call(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "error_isdigit_free_call",
                                            "is a string method"));
}

/* A char carries ONLY the classification methods: a str method (upper) on a
 * char is rejected, pinned by message. */
static void
test_tc_char_no_str_method(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "error_char_no_upper",
                                            "char has no method"));
}

/* The `@flags` admission is exactly a same-enum flags pair: `in` on a plain
 * enum, bitwise on a plain enum, and shifts even under `@flags` all stay
 * rejected — each pinned by message so a broadened admission is caught. */
static void
test_tc_flags_rejections(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_flags_in_plain_enum",
                          "'in' needs a '@flags' enum on the right to test "
                          "membership, got the plain enum E"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_flags_bitor_plain_enum",
                          "'bitwise operator' requires integer operands"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_flags_shift_rejected",
                          "'bitwise operator' requires integer operands"));
}

/* gitea #539: a program of N structs and N tasks is resolved by name in O(1)
 * a lookup, not O(N). struct_lookup / sig_lookup used to scan every
 * declaration, so the check roughly quadrupled per doubling of N (#525). The
 * pin counts the index rows the lookups examine (deterministic, unlike a
 * clock) on 4x as many declarations: a hashed lookup examines O(1) rows, so
 * the total grows ~4x, where a scan would grow ~16x. */
static size_t
rows_examined_checking_chain_program(int n)
{
    size_t cap = (size_t)n * 220 + 128;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t at = (size_t)snprintf(src, cap, "\"\"\"m\"\"\"\n");
    for (int i = 0; i < n; i++) {
        at += (size_t)snprintf(
            src + at, cap - at,
            "struct S%d:\n    \"\"\"s\"\"\"\n    x: int\n\n\n", i);
        at += (size_t)snprintf(src + at, cap - at,
                               "task f%d(a: S%d) -> int:\n    \"\"\"t\"\"\"\n"
                               "    return a.x + %s\n\n\n",
                               i, i, i == 0 ? "0" : "1");
    }
    (void)snprintf(src + at, cap - at,
                   "task main() -> int:\n    \"\"\"m\"\"\"\n"
                   "    return f%d(S%d(2))\n",
                   n - 1, n - 1);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    size_t before = velo_lang_typecheck_nameidx_rows_examined();
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    size_t used = velo_lang_typecheck_nameidx_rows_examined() - before;
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return used;
}

static void
test_tc_name_lookup_is_constant_time_per_decl(void)
{
    size_t n_small = rows_examined_checking_chain_program(400);
    size_t n_big = rows_examined_checking_chain_program(1600);
    char msg[96];
    snprintf(msg, sizeof msg, "400 decls: %zu rows, 1600 decls: %zu rows",
             n_small, n_big);
    TEST_ASSERT_TRUE_MESSAGE(n_small > 0, msg);
    TEST_ASSERT_TRUE_MESSAGE(n_big < 6 * n_small, msg);
}

/* gitea #1305: a protocol, sum, enum or refinement type named in an
 * annotation resolves through a name index too. Each lookup used to test the
 * scope of every such declaration, and that test scans the imports, so a
 * derive-heavy program's check grew with the size of every module it
 * imported. The pin counts the scope tests one check makes on N, then 4N,
 * declarations of each kind with one task naming one of each: an
 * index tests O(1) rows a lookup (~4x the total), a scan O(N) (~16x). */
static size_t
scope_tests_checking_type_kinds(int n)
{
    size_t cap = (size_t)n * 520 + 128;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t at = (size_t)snprintf(src, cap, "\"\"\"m\"\"\"\n");
    for (int i = 0; i < n; i++) {
        at += (size_t)snprintf(
            src + at, cap - at,
            "struct A%d:\n    \"\"\"s\"\"\"\n    x: int\n\n\n"
            "struct B%d:\n    \"\"\"s\"\"\"\n    y: int\n\n\n"
            "type U%d = A%d | B%d\n\n\n"
            "enum E%d:\n    \"\"\"e\"\"\"\n    ON = 1\n\n\n"
            "protocol P%d:\n    \"\"\"p\"\"\"\n    def get(self) -> int\n\n\n"
            "type R%d = int where self > 0\n\n\n"
            "task f%d(p: P%d, u: U%d, e: E%d, r: R%d) -> int:\n"
            "    \"\"\"t\"\"\"\n    return p.get()\n\n\n",
            i, i, i, i, i, i, i, i, i, i, i, i, i);
    }
    (void)snprintf(src + at, cap - at,
                   "task main() -> int:\n    \"\"\"m\"\"\"\n    return 0\n");
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    size_t before = velo_ast_reachable_as_calls();
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    size_t used = velo_ast_reachable_as_calls() - before;
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return used;
}

static void
test_tc_type_kind_lookup_is_constant_time_per_decl(void)
{
    size_t n_small = scope_tests_checking_type_kinds(300);
    size_t n_big = scope_tests_checking_type_kinds(1200);
    char msg[96];
    snprintf(msg, sizeof msg, "300 decls: %zu tests, 1200 decls: %zu tests",
             n_small, n_big);
    TEST_ASSERT_TRUE_MESSAGE(n_small > 0, msg);
    TEST_ASSERT_TRUE_MESSAGE(n_big < 6 * n_small, msg);
}

/* fault(msg) (gitea #1127): a str message, nothing else. */
void
test_tc_fault_msg(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", "fault_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "fault_takes_a_str",
                                            "fault() cannot take int"));
}

/* gitea #22: a size literal is an int of bytes; it is refused where a
 * duration goes, beside a duration under `|`, and past int64. */
static void
test_tc_size_literals(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "size_literals_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "domain_memory_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "domain_deadline_literal_in_range_and_computed"));
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"error_size_literal_as_sleep",
         "sleep takes a duration, got the size 4KB"},
        {"error_size_literal_as_domain_deadline",
         "Domain takes a duration, got the size 300KB"},
        {"error_size_literal_negated_as_domain_deadline",
         "Domain takes a duration, got the size 300KB"},
        {"error_size_literal_as_select_timeout",
         "timeout takes a duration, got the size 1MB"},
        {"error_duration_or_size",
         "'|' between a duration and a size is a bitwise OR"},
        {"error_size_literal_out_of_range",
         "size literal 10000000TB is out of range"},
        {"error_size_literal_as_timeout_kwarg",
         "timeout= takes a duration, got the size 2KB"},
        {"error_chan_capacity_size_too_big", "a literal at most 2147483647"},
        {"error_domain_deadline_literal_zero",
         "Domain requires a deadline of 1..2^32-1 ms (Domain() or Domain(None) "
         "for none), got a literal of 0 ms"},
        {"error_domain_deadline_literal_negative", "got a literal of -5 ms"},
        {"error_domain_deadline_literal_plus_zero", "got a literal of 0 ms"},
        {"error_domain_deadline_literal_too_big",
         "got a literal of 4294967296 ms"},
        {"error_domain_memory_duration",
         "Domain's 'memory' takes a size in bytes, got the duration 50ms"},
        {"error_domain_memory_below_floor",
         "Domain's memory budget 300KB is below the 1MB floor"},
        {"error_domain_memory_not_literal",
         "Domain's 'memory' takes a size literal (64MB) or 0"},
        {"error_domain_memory_twice", "Domain takes one 'memory='"},
        {"error_domain_session_not_session",
         "Domain's 'session' takes an os.Session, got int"},
        {"error_domain_session_user_struct",
         "Domain's 'session' takes an os.Session, got Session (a struct "
         "not from `os`)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    /* A `session=` item is not a second `memory=`, so the third item is. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_domain_memory_twice_beside_session",
                           "Domain takes one 'memory='"));
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS, velo_case_load("typecheck", "error_domain_session_twice",
                                     &loaded, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "Domain takes one 'session='"), diag.msg);
    velo_lang_loaded_free(&loaded);
}

/* Run @p name's loaded program through the VM and the C backend: both refuse
 * it with a message carrying @p want (one shared checker). */
static void
assert_both_backends_refuse(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("typecheck", name, &loaded, NULL), name);
    velo_lang_eval_diag_t vd = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        velo_lang_run_vm(loaded.merged, "main", NULL, NULL, &vd), name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(vd.msg, want), vd.msg);
    char *c_out = NULL;
    size_t c_len = 0;
    FILE *cap = velo_open_memstream(&c_out, &c_len);
    TEST_ASSERT_NOT_NULL_MESSAGE(cap, name);
    velo_lang_eval_diag_t cd = {0};
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, cap, &cd);
    fclose(cap);
    free(c_out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cd.msg, want), cd.msg);
    velo_lang_loaded_free(&loaded);
}

/* `@positive[...]`: a literal under 1 for a marked parameter is refused at
 * the call by the shared checker, on both backends. */
static void
test_tc_positive_param_literals(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"error_positive_stdlib_total_timeout_zero",
         "'total_timeout' of 'get' must be positive (the run time faults on "
         "it), got the literal 0"},
        {"error_positive_stdlib_io_timeout_negative_positional",
         "'io_timeout' of 'get' must be positive (the run time faults on it), "
         "got the literal -5"},
        {"error_positive_stdlib_duration_zero",
         "'io_timeout' of 'get' must be positive"},
        {"error_positive_ws_connect_zero",
         "'io_timeout' of 'ws_connect' must be positive"},
        {"error_positive_ws_recv_message_timeout_zero",
         "'message_timeout' of 'ws_recv' must be positive"},
        {"error_positive_user_task_zero", "'t' of 'wait_for' must be positive"},
        {"error_positive_names_non_parameter",
         "'@positive' names 'nope', which is not a parameter of task "
         "'wait_for'"},
        {"error_positive_generic_task_zero",
         "'t' of 'wait_g' must be positive"},
        {"error_positive_spawn_zero", "'t' of 'wait_for' must be positive"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
        assert_both_backends_refuse(rows[i].name, rows[i].want);
    }
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_case_load("typecheck",
                                         "positive_literal_accepted_forms",
                                         &loaded, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_module_docstring_required);
    RUN_TEST(test_tc_scalars_ok);
    RUN_TEST(test_tc_int_widens_to_float);
    RUN_TEST(test_tc_string_ok);
    RUN_TEST(test_tc_string_functions_ok);
    RUN_TEST(test_tc_error_string_functions);
    RUN_TEST(test_tc_error_string_plus_number);
    RUN_TEST(test_tc_error_string_arithmetic);
    RUN_TEST(test_tc_conversions_ok);
    RUN_TEST(test_tc_error_convert_aggregate);
    RUN_TEST(test_tc_math_module_ok);
    RUN_TEST(test_tc_const_decl);
    RUN_TEST(test_tc_const_aggregates);
    RUN_TEST(test_tc_const_aggregate_module_qualified);
    RUN_TEST(test_tc_error_math_bool_arg);
    RUN_TEST(test_tc_fstring_ok);
    RUN_TEST(test_tc_format_spec_ok);
    RUN_TEST(test_tc_error_format_bad_arg_type);
    RUN_TEST(test_tc_float_not_assignable_to_int);
    RUN_TEST(test_tc_truthy_condition);
    RUN_TEST(test_tc_bool_is_int);
    RUN_TEST(test_tc_logical_value_returning);
    RUN_TEST(test_tc_docstring_missing_is_a_note);
    RUN_TEST(test_tc_bare_string_statement_is_a_note);
    RUN_TEST(test_tc_dead_fstring_statement);
    RUN_TEST(test_tc_fstring_hole_error_names_its_line);
    RUN_TEST(test_tc_docstring_note_promoted);
    RUN_TEST(test_tc_pop_remove_methods);
    RUN_TEST(test_tc_chr_char_int_only);
    RUN_TEST(test_tc_str_classification_free_call);
    RUN_TEST(test_tc_char_no_str_method);
    RUN_TEST(test_tc_flags_rejections);
    RUN_TEST(test_tc_type_kind_lookup_is_constant_time_per_decl);
    RUN_TEST(test_tc_name_lookup_is_constant_time_per_decl);
    RUN_TEST(test_tc_fault_msg);
    RUN_TEST(test_tc_size_literals);
    RUN_TEST(test_tc_positive_param_literals);
    return UNITY_END();
}
