/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_extern_export.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * @extern, @native and @export checking.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/extern_export.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdio.h>
#include <string.h>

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

/* `@export` (EMB1) makes a task callable from C through `velo --emit-lib`.
 * What may CROSS is the CHECKER's rule, not the backend's — the `@extern`
 * precedent: a declaration whose signature cannot cross a C boundary is wrong
 * in the program, not wrong in one invocation of one backend, so `velo
 * prog.velo` refuses it too and both backends agree about which programs
 * exist. (Whether the task lowers to a plain C SYMBOL is asynchrony, which
 * only the C backend knows; that half is the --emit-lib gate's and is pinned
 * by the codegen suite.) */
void
test_export_signature_is_validated(void)
{
    /* `str` and `bytes` CROSS (gitea #350 S1, closing #200): the two named
     * refusals that stood here while the ownership question was open are
     * retired, and this row is what makes their retirement a pin rather than
     * a deletion. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "export_str_crosses_both_ways"));
    /* What still cannot cross is refused BY NAME — the parameter AND its
     * type, spelled — in both positions. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_non_scalar_param_is_refused",
                          "parameter 'xs' has type 'List[List[int]]', which "
                          "cannot cross the C boundary — a nested List"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_list_return_is_refused",
                          "returns 'List[List[int]]', which cannot cross the C "
                          "boundary — a nested List"));
    /* The scalar set is three exact names: a struct that SHADOWS an
     * `@extern`-table spelling is not a scalar (it used to pass) — since S2
     * it is walked as the STRUCT it is, so the refusal names its field. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_shadowed_fixed_width_is_refused",
                          "parameter 'a': i32.xs is Set[int]"));
    /* gitea #350 S2: a NON-GENERIC STRUCT and an ENUM cross (the positive
     * row for every path-naming refusal below). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "export_struct_crosses_both_ways"));
    /* The recursive rule (design §6) names the FIELD PATH to the refused
     * field and the reason — one row per refused kind, so a rule that lost
     * one kind, or stopped descending, fails a named row. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_wide_enum_is_refused",
                          "enum member 'HUGE' = 4294967296 needs >32 bits"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "export_struct_set_field_is_refused",
            "parameter 'p': Point.tags is Set[str] — a Dict/Set"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_nested_struct_field_path_is_refused",
                          "parameter 'l': Line.a.tags is Set[str]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_struct_return_field_is_refused",
                          "returns 'Bag': Bag.items is Set[int] — a Dict/Set"));
    /* gitea #350 S3: a `List[T]` CROSSES for every element kind a struct
     * field admits (the positive row), a nested list and a list of a sum are
     * refused by name, an element struct's refused field is path-named with
     * the element step (`Bag.items[].tags`; `Point.tags` when the list is the
     * parameter itself), and a refused element keeps its own reason. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "export_list_crosses_both_ways"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "export_list_of_sum_crosses"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_list_element_field_path_is_refused",
                          "parameter 'b': Bag.items[].tags is Set[str] — a "
                          "Dict/Set (DEC-X-13)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "export_list_param_element_field_is_refused",
            "parameter 'ps': Point.tags is Set[str] — a Dict/Set"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_list_of_refused_element_is_refused",
                          "parameter 'xs' has type 'List[Dict[str, int]]', "
                          "which cannot cross the C boundary — a Dict/Set "
                          "(DEC-X-13)"));
    /* gitea #350 S4 (DEC-X-6): a SUM crosses as a parameter, a return, a
     * struct field and a list element (the positive rows, one recursive), a
     * refused field inside a VARIANT is path-named with the variant step
     * (`Holder.v<Rect>.tags`; `Shape<Rect>.tags` when the sum is the
     * parameter; `Bag.items[]<Rect>.tags` through a list), and a PROTOCOL
     * stays refused by name (DEC-X-13) in every position. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "export_sum_field_crosses"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "export_sum_crosses_both_ways"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_sum_variant_field_path_is_refused",
                          "parameter 'h': Holder.v<Rect>.tags is Set[int] — "
                          "a Dict/Set (DEC-X-13)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_sum_param_variant_path_is_refused",
                          "parameter 's': Shape<Rect>.tags is Set[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_list_of_sum_element_path_is_refused",
                          "parameter 'b': Bag.items[]<Rect>.tags is Set[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_sum_return_variant_path_is_refused",
                          "returns 'Shape': Shape<Rect>.tags is Set[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_list_of_sum_param_variant_path_is_refused",
                          "parameter 'ss': Shape<Rect>.tags is Set[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_protocol_param_is_refused",
                          "parameter 'h' has type 'Handler', which cannot "
                          "cross the C boundary — a protocol (export a sum "
                          "type)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_nocopy_param_is_refused",
                          "parameter 't' has type 'Tok', which cannot cross "
                          "the C boundary — a @nocopy struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_nocopy_return_is_refused",
                          "returns 'Tok', which cannot cross the C boundary "
                          "— a @nocopy struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_nocopy_holder_is_refused",
                          "parameter 'h': Holder.t is Tok — a @nocopy "
                          "struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_nocopy_list_holder_is_refused",
                          "parameter 'hs': Holder.t is Tok — a @nocopy "
                          "struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "export_plain_struct_with_nocopy_in_program_crosses"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_protocol_field_is_refused",
                          "parameter 'x': Holder.h is Handler — a protocol "
                          "(export a sum type)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_list_of_protocol_is_refused",
                          "parameter 'hs' has type 'List[Handler]', which "
                          "cannot cross the C boundary — a protocol (export a "
                          "sum type)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_refinement_is_refused",
                          "has type 'Pos', which cannot cross the C boundary "
                          "— a refinement type"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_generic_struct_is_refused",
                          "has type 'Box[int]', which cannot cross the C "
                          "boundary — a generic struct"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_struct_dict_field_is_refused",
                          "Cfg.m is Dict[str, int] — a Dict/Set"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_struct_chan_field_is_refused",
                          "Pipe.ch is Chan[int] — an engine-owned handle"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_extern_struct_is_refused",
                          "has type 'Db', which cannot cross the C boundary — "
                          "an opaque @extern handle"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_extern_record_is_refused",
                          "has type 'TS', which cannot cross the C boundary — "
                          "an @extern C record"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_struct_tuple_field_is_refused",
                          "Rec.t is Tuple[int, int] — a Tuple"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_struct_array_field_is_refused",
                          "W.w is Array[F32] — an Array"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_struct_func_field_is_refused",
                          "a function value"));
    /* The reason's TAIL survives a long annotation (the type is capped, the
     * rule text never). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "export_long_annotation_keeps_the_reason",
                          "has type 'Dict[str, List[Tuple...', which cannot "
                          "cross the C boundary — a Dict/Set (DEC-X-13)"));
    /* A fallible return names its own answer rather than spelling '?'. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_fallible_return_is_refused",
                          "returns a fallible `T ! E` result"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "export_needs_a_return_type",
                                            "needs an explicit return type"));
    /* Refused at the GENERIC ORIGINAL: the concrete clones the later passes
     * see carry no type parameters, so a check placed only there never fires
     * (measured — this program ran clean before the check moved). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "export_on_a_generic_is_refused",
                                            "cannot be generic"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "export_on_a_body_less_task_is_refused",
                          "implementation is already C"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "export_varargs_is_refused",
                                            "cannot take '*args'"));
    /* Position: the g_attrs row alone refuses every non-task slot. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "export_on_a_struct_is_refused",
                                            "cannot be used here"));
    /* THE POSITIVE ROW. Without it every refusal above would also pass under
     * a rule that refused `@export` outright. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "export_scalars_are_accepted"));
}

/* `@native` binds a body-less task to velo's builtin registry (gitea issue
 * #12). All three rejections are the DECLARATION's, so a bad binding fails in
 * the module that wrote it rather than in every program that imports it. */
void
test_native_binding_is_validated(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_unknown_builtin",
                                            "names no known builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_arity_mismatch",
                                            "parameter(s) but the builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_needs_return_type",
                                            "needs an explicit return type"));
    /* gitea #688: a body-less task read as a function value is refused. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_value_assign",
                          "'cabs' is a body-less '@extern' task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_value_arg",
                          "'cabs' is a body-less '@extern' task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_value_list_elem",
                          "'cabs' is a body-less '@extern' task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_value_struct_field",
                          "'cabs' is a body-less '@extern' task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_value_return",
                          "'cabs' is a body-less '@extern' task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_value_lambda_body",
                          "'cabs' is a body-less '@extern' task"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck", "native_value_assign",
                                             "is a body-less '@native' task"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "gen_value_assign",
                          "'g' is a generator and cannot be used as a "
                          "function value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "gen_value_arg",
                          "'g' is a generator and cannot be used as a "
                          "function value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "gen_value_list_elem",
                          "'g' is a generator and cannot be used as a "
                          "function value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "gen_value_return",
                          "'g' is a generator and cannot be used as a "
                          "function value"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "gen_value_call_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "extern_value_wrapper_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "extern_typename_accepted"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_types("typecheck", "native_typeof_accepted"));
    /* The module scoping itself — the capability this slice exists for. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_types_msg("typecheck",
                                            "native_is_not_a_global_builtin",
                                            "unknown function 'popcount'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_bodied_is_rejected",
                                            "must have no body"));
    /* The ARG_BOOL / RET_NONE discipline (the deferred-gate rows). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_bool_param_must_match",
                                            "does not match what the "
                                            "builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_none_return_must_match",
                                            "returns a type the builtin"));
    /* The two that DIVERGED / CRASHED before the row's contract was checked. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_param_type_must_match",
                                            "does not match what the builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_int_arg_must_match",
                                            "does not match what the builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_chan_int_arg_must_match",
                                            "does not match what the builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_str_arg_must_match",
                                            "does not match what the builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_int_arg_must_match_regex",
                                            "does not match what the builtin"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "native_return_type_must_match",
                                            "returns a type the builtin"));
}

/* gitea #79: an `@extern` task with a body used to be tolerated as an INERT
 * decorator (checked and run as an ordinary task, `@extern` ignored, the C
 * symbol never referenced) — accepting-and-ignoring, not a working binding.
 * `@native`'s bodied rejection above is the precedent this mirrors. */
void
test_extern_bodied_is_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_bodied_is_rejected",
                                            "must have no body"));
}

void
test_tc_error_native_arity(void)
{
    /* The native TABLE's arity check (min_args/max_args on the row), which is
     * why these must name a builtin that is still in the table — pointing them
     * at math's sqrt would silently retarget them onto the task-call arity
     * check and leave this one untested. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_native_arity_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_native_arity_2"));
}

/* `@extern` declarations type-check: an opaque handle struct is a nominal type
 * and a foreign function's signature resolves, so a program that uses them is
 * accepted by the front end (the backends refuse to RUN it until Slices 3-4).
 * The misuse rules — construction, a bad key set, a non-boundary type, a
 * generic extern, a missing return, `@derive` on a handle, and spawning a
 * foreign function — are each a type error. */
void
test_tc_extern(void)
{
    /* A well-formed extern program is accepted. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc("@extern[header=\"h.h\", name=\"C_H\"]\n"
                         "struct Handle\n"
                         "@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
                         "task mk(w: int, h: int) -> Handle\n"
                         "task main() -> int:\n"
                         "    \"\"\"d\"\"\"\n"
                         "    h: Handle = mk(4, 5)\n"
                         "    return 0\n"));

    /* An opaque handle cannot be constructed — it comes from an extern fn. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"C_H\"]\nstruct Handle\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    h: Handle = Handle()\n    return 0\n"));

    /* A function with NO lib= is a HOST-symbol binding (resolved against the
     * running process) — valid, the shape the stdlib `secrets` module uses. A
     * struct still rejects lib=. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"h.h\", name=\"mk\"]\ntask mk() -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return mk()\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"C_H\", lib=\"x.so\"]\n"
           "struct Handle\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* str is a boundary type — as a param AND as a return (a `const char *`:
     * bytes in, a copy out). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"h.h\", name=\"slen\", lib=\"x.so\"]\n"
           "task slen(s: str) -> int\n"
           "@extern[header=\"h.h\", name=\"tag\", lib=\"x.so\"]\n"
           "task tag() -> str\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    t: str = tag()\n    return slen(t)\n"));

    /* GRADUATED (T-BOOL): bool IS a boundary type now — the int-width C
     * boolean (the row moved from a refusal; a genuinely-non-boundary
     * type keeps the negative pin in test_tc_extern_bool's Out case and
     * the list/struct refusals elsewhere in this function). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
           "task mk(b: bool) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return mk(True)\n"));

    /* An extern function needs an explicit return type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"go\", lib=\"x.so\"]\n"
           "task go(x: int)\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    go(1)\n    return "
           "0\n"));

    /* An opaque handle cannot be generic, nor carry `@derive`. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"C_H\"]\nstruct Handle[T]\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@derive[str]\n@extern[header=\"h.h\", name=\"C_H\"]\n"
           "struct Handle\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* An extern function is call-only — it cannot be spawned. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
           "task mk(w: int) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    with Domain() as d:\n"
           "        a = spawn mk(3) inside d\n"
           "        return await a\n"
           "    return 0\n"));

    /* An opaque handle cannot be a sum variant (no fields to match on, no C
     * type to extract it back to from the tagged representation). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"C_H\"]\nstruct Handle\n"
           "struct Box:\n    v: int\n"
           "type Thing = Handle | Box\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* An opaque handle has no string form: print(), str(), and an f-string hole
     * each reject it (rendering it would spell the wrong C type natively). */
    const char *mk = "@extern[header=\"h.h\", name=\"C_H\"]\nstruct Handle\n"
                     "@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
                     "task mk() -> Handle\n";
    char prog[512];
    snprintf(prog, sizeof prog, "%s%s", mk,
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    h: Handle = mk()\n    print(h)\n    return 0\n");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(prog));
    snprintf(prog, sizeof prog, "%s%s", mk,
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    h: Handle = mk()\n    s: str = str(h)\n    return 0\n");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(prog));
    snprintf(prog, sizeof prog, "%s%s", mk,
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    h: Handle = mk()\n    s: str = f\"{h}\"\n    return 0\n");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(prog));

    /* gitea #739: the refusal holds at ANY container depth (a List[Handle]
     * print segfaulted: the walker read the two-slot cell as a struct
     * pointer). List, Dict value, Set-free tuple position, nested. */
    {
        static const char *const bodies[] = {
            "    xs: List[Handle] = [mk()]\n    print(xs)\n",
            "    d: Dict[str, Handle] = {\"a\": mk()}\n    print(d)\n",
            "    t: Tuple[int, Handle] = (1, mk())\n    print(t)\n",
            "    xs: List[List[Handle]] = [[mk()]]\n    print(xs)\n",
        };
        for (size_t i = 0; i < sizeof bodies / sizeof bodies[0]; i++) {
            snprintf(prog, sizeof prog, "%s%s%s", mk,
                     "task main() -> int:\n    \"\"\"d\"\"\"\n", bodies[i]);
            size_t n = strlen(prog);
            snprintf(prog + n, sizeof prog - n, "    return 0\n");
            TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(prog));
        }
        /* ...and no over-refusal: a struct holding a handle field prints
         * (opaque #<Name>), as does a plain list. */
        snprintf(prog, sizeof prog, "%s%s", mk,
                 "struct W:\n    h: Handle\n    n: int\n"
                 "task main() -> int:\n    \"\"\"d\"\"\"\n"
                 "    w = W(mk(), 1)\n    print(w)\n"
                 "    xs: List[int] = [1]\n    print(xs)\n    return 0\n");
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc(prog));
    }

    /* Fixed-width boundary types (i8..i64 / u8..u64 / f32/f64) are legal in an
     * extern signature and present as int/float to velo; a call passes velo
     * int/float args and reads an int/float result. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc("@extern[header=\"h.h\", name=\"f\", lib=\"x.so\"]\n"
                         "task f(a: i32, b: u16, c: f32) -> f64\n"
                         "task main() -> int:\n    \"\"\"d\"\"\"\n"
                         "    y: float = f(1, 2, 3.0)\n    return 0\n"));

    /* But a fixed-width type is @extern-boundary-only: unknown anywhere else.
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    x: i32 = 5\n    return x\n"));

    /* A native (transparent) @extern struct -- a bodied @extern struct with
     * fixed-width fields -- is accepted; velo constructs it and reads/writes
     * its fields (velo-facing int/float). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"h.h\", name=\"ImageInfo\"]\n"
           "struct ImageInfo:\n    width: u32\n    height: u32\n    scale: "
           "f32\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    mut info: ImageInfo = ImageInfo(4, 5, 2.0)\n"
           "    info.width = 8\n    return info.width + info.height\n"));

    /* Its fields must be boundary scalars; a non-boundary field is rejected. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"S\"]\n"
           "struct S:\n    ok: i32\n    bad: str\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* A native @extern struct cannot have methods (it is a plain C record). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"S\"]\n"
           "struct S:\n    x: i32\n    def get(self) -> int:\n"
           "        \"\"\"m\"\"\"\n        return self.x\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* A native @extern struct is a legal foreign-function PARAMETER (passed by
     * pointer): the call passes the velo struct. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"h.h\", name=\"S\"]\n"
           "struct S:\n    w: u32\n    h: u32\n"
           "@extern[header=\"h.h\", name=\"fill\", lib=\"x.so\"]\n"
           "task fill(s: S) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    mut s: S = S(1, 2)\n    fill(s)\n    return s.w\n"));

    /* It can also be RETURNED by value: the wrapper rebuilds the returned C
     * struct as a velo struct field by field. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc("@extern[header=\"h.h\", name=\"S\"]\n"
                         "struct S:\n    w: u32\n    h: u32\n"
                         "@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
                         "task mk(w: i32, h: i32) -> S\n"
                         "task main() -> int:\n    \"\"\"d\"\"\"\n"
                         "    s: S = mk(3, 4)\n    return s.w + s.h\n"));

    /* A native @extern struct is capped at VELO_EXTERN_MAX_FIELDS (32) fields:
     * more would overflow the by-pointer marshaller's fixed layout, so it is
     * rejected up front rather than silently truncated. */
    char big[2048];
    int n = snprintf(big, sizeof big,
                     "@extern[header=\"h.h\", name=\"Big\"]\nstruct Big:\n");
    for (int i = 0; i < 33; i++) {
        n += snprintf(big + n, sizeof big - (size_t)n, "    f%d: i32\n", i);
    }
    snprintf(big + n, sizeof big - (size_t)n,
             "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc(big));

    /* --- R3 (scheduler-scale S7b-2): a runtime="complex" extern call is
     * refused where there is no task to park — a GENERATOR body and a
     * DUNDER body — as a COMPILE error on both backends (the VM's no_park
     * runtime fence stays as the belt for indirect routes). Unit-pinned
     * here so the fence runs platform-independently (the system rows are
     * fixture-driven); the same call from main is fine. --- */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"m.h\", name=\"slow\", lib=\"m\", "
           "runtime=\"complex\"]\n"
           "task slow(x: float) -> float\n"
           "task gen() -> yields float:\n    \"\"\"d\"\"\"\n"
           "    yield slow(0.0)\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    for v in gen():\n        print(v)\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"m.h\", name=\"slow\", lib=\"m\", "
           "runtime=\"complex\"]\n"
           "task slow(x: float) -> float\n"
           "struct P:\n    x: float\n"
           "    def __str__(self) -> str:\n        \"\"\"d\"\"\"\n"
           "        return f\"P({slow(self.x)})\"\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    p: P = P(x=0.0)\n    print(p)\n    return 0\n"));

    /* --- free= (T-CAP a): the transfer-full releaser — a str RETURN
     * only (a scalar needs no free; a handle's lifetime is the
     * refcount arc's); a struct and a coroutine reject it in the meta
     * layer. Platform-independent pins, the R3 convention. --- */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("@extern[header=\"s.h\", name=\"esc\", lib=\"x\", "
                             "free=\"myfree\"]\n"
                             "task esc(s: str) -> str\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    print(esc(\"a\"))\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", "
                             "free=\"free\"]\n"
                             "task f(v: i32) -> i32\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return f(1)\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"s.h\", name=\"H\", free=\"free\"]\n"
           "struct H\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    /* An outs-carrying extern whose C return is NOT str: free= is a
     * no-op there and must be refused (review SF1 — the extern_has_outs
     * skip silently accepted it). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"g\", lib=\"x\", "
                             "free=\"free\"]\n"
                             "task g(a: i32, o: Out[i32]) -> i32\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    r, ov = g(1)\n    return int(r)\n"));
    /* --- List[str] at the boundary (T-CAP b): a PARAMETER only — a
     * returned array has no owner-side answer — and only the str
     * element. --- */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("@extern[header=\"s.h\", name=\"jv\", lib=\"x\"]\n"
                             "task jv(sep: str, parts: List[str]) -> str\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    print(jv(\"-\", [\"a\"]))\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\"]\n"
                             "task f(xs: List[int]) -> i32\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return int(f([1]))\n"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"g\", lib=\"x\"]\n"
                             "task g() -> List[str]\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return len(g())\n"));
    /* runtime= + List[str]: a CHECKER error (the borrow cannot cross a
     * dispatch — review SF3 hoisted this from a mid-run marshal error;
     * the marshal refusal stays as the belt). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"h\", lib=\"x\", "
                             "runtime=\"complex\"]\n"
                             "task h(xs: List[str]) -> i32\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    v: int = int(h([\"a\"]))\n    return v\n"));

    /* --- List[u8] at the boundary (T-CAP c, gitea #35): a PARAMETER
     * only, paired with array_len= naming the C function's coupled
     * length parameter (auto-supplied from the list's own count and
     * omitted from the velo signature entirely). --- */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", "
                             "array_len=\"length\"]\n"
                             "task f(xs: List[u8]) -> str\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    print(f([1]))\n    return 0\n"));
    /* A `List[u8]` parameter with no array_len=: still refused, exactly
     * as a bare `List[int]` already is (no length to auto-supply). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\"]\n"
                             "task f(xs: List[u8]) -> int\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return int(f([1]))\n"));
    /* array_len= with NO List[u8] parameter to couple to. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", "
           "array_len=\"length\"]\n"
           "task f(x: int) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return f(1)\n"));
    /* array_len= with TWO List[u8] parameters: only one counted array is
     * admitted per declaration (array_len= is one string). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", "
                             "array_len=\"length\"]\n"
                             "task f(xs: List[u8], ys: List[u8]) -> int\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return int(f([1], [2]))\n"));
    /* A non-u8 element width stays refused today (i32/f64 siblings are
     * not proven yet) — the same "not a boundary type" refusal a plain
     * List[int] already gets. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", "
                             "array_len=\"length\"]\n"
                             "task f(xs: List[i32]) -> int\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    return int(f([1]))\n"));
    /* runtime= + List[u8]: refused too — the blanket List[...] refusal
     * above covers every list kind alike, conservatively, even though
     * this one's buffer is a copy rather than a borrow. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", "
                             "array_len=\"length\", runtime=\"complex\"]\n"
                             "task f(xs: List[u8]) -> i32\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    v: int = int(f([1]))\n    return v\n"));
    /* array_len= must not be empty (the header=/name=/lib= convention). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"s.h\", name=\"f\", lib=\"x\", array_len=\"\"]\n"
           "task f(xs: List[u8]) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    return int(f([1]))\n"));
    /* array_len= on a STRUCT rejects in the META layer (mirrors free=/
     * emit_cast='s position fence: a struct has no C call to name a
     * length parameter of). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"s.h\", name=\"S\", array_len=\"length\"]\n"
           "struct S\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    /* array_len= on a COROUTINE rejects in the META layer too (mirrors
     * free='s coroutine fence directly below). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"t\", coroutine=True, "
           "array_len=\"length\"]\n"
           "task t() -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* free= on a COROUTINE rejects in the META layer (review SF5: the
     * coroutine path returns before check_extern_task's free= rule, so
     * without the meta arm it would be silently ignored). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"t\", coroutine=True, "
           "free=\"free\"]\n"
           "task t() -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* --- coroutine `@extern` (coroutine=True): a spawn-service module task ---
     */

    /* A well-formed coroutine extern: module= + name=, returns None, a Chan
     * param; spawned inside a Domain, talking over the channel. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[module=\"m\", name=\"worker\", coroutine=True]\n"
           "task worker(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    ch: Chan[int] = Chan()\n"
           "    with Domain() as dom:\n"
           "        spawn worker(ch) inside dom\n"
           "    return recv(ch)\n"));

    /* A coroutine extern returns None (it communicates over a channel). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True]\n"
           "task w(ch: Chan[int]) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* A coroutine extern takes no header= / lib= (it is a module task). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", header=\"h.h\", coroutine=True]\n"
           "task w() -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* module= requires coroutine=True (a blocking extern uses header=/lib=). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\"]\ntask w() -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* A coroutine extern is spawn-only — a direct call is rejected. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True]\n"
           "task w(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    ch: Chan[int] = Chan()\n    w(ch)\n    return 0\n"));

    /* A coroutine param must be a Chan or a scalar — a List is rejected. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True]\n"
           "task w(xs: List[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* coroutine=True is for a task, not a struct. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"S\", coroutine=True]\nstruct S\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* borrows=True (gitea #968) is for a C function: a struct and a
     * coroutine refuse it; a blocking extern takes it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"S\", borrows=True]\nstruct S\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True, borrows=True]\n"
           "task w(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"string.h\", name=\"strlen\", lib=\"c\", "
           "borrows=\"yes\"]\n"
           "task c_strlen(s: str) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"string.h\", name=\"strlen\", lib=\"c\", "
           "borrows=True]\n"
           "task c_strlen(s: str) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    return c_strlen(\"abc\")\n"));

    /* contained=True (#13 S6.1, DEC-TEST-36) is for a C function too. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[header=\"h.h\", name=\"S\", contained=True]\nstruct S\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True, contained=True]\n"
           "task w(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[header=\"string.h\", name=\"strlen\", lib=\"c\", "
           "contained=True]\n"
           "task c_strlen(s: str) -> int\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    return c_strlen(\"abc\")\n"));

    /* coroutine= is a BOOLEAN key: a string value is a surface error. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=\"yes\"]\n"
           "task w(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));

    /* A coroutine extern scalar config param (int) is fine alongside a Chan. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc("@extern[module=\"m\", name=\"worker\", coroutine=True]\n"
           "task worker(ch: Chan[int], n: int) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    ch: Chan[int] = Chan()\n"
           "    with Domain() as dom:\n"
           "        spawn worker(ch, 3) inside dom\n"
           "    return recv(ch)\n"));

    /* A coroutine spawn is FIRE-AND-SERVE (typed None): its result cannot be
     * BOUND — so both backends decline the same programs off the one checker.
     */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True]\n"
           "task w(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    ch: Chan[int] = Chan()\n"
           "    with Domain() as dom:\n"
           "        a = spawn w(ch) inside dom\n"
           "    return 0\n"));

    /* ... nor AWAITED (a coroutine spawn is not a future). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc("@extern[module=\"m\", name=\"w\", coroutine=True]\n"
           "task w(ch: Chan[int]) -> None\n"
           "task main() -> int:\n    \"\"\"d\"\"\"\n"
           "    ch: Chan[int] = Chan()\n"
           "    with Domain() as dom:\n"
           "        r: int = await spawn w(ch) inside dom\n"
           "    return r\n"));
}

/* `Out[T]` — an `@extern` parameter the C callee WRITES THROUGH. The
 * velo-facing signature is DERIVED from the declaration (which stays a faithful
 * transcription of the C prototype): the out slot takes no argument and its
 * type joins the C result in a return tuple, so `sqlite3_open` is written with
 * two parameters and called with one, yielding two values.
 *
 * A `None` C return contributes nothing to that tuple, so a void callee with a
 * single out returns it BARE — which is also what keeps a real 1-tuple
 * (`Tuple[T]`) distinct and spellable. */
static void
test_tc_extern_out(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "extern_out_rewrites_return"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "extern_out_void_return_is_bare"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_out_takes_no_argument",
                                            "too many positional arguments"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_out_not_nameable",
                                            "is an out parameter"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_out_outside_extern",
                          "only valid as an '@extern' parameter type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_out_needs_one_type",
                                            "'Out' takes a single type"));
    /* The binder's decl cursor: an out in a NON-FINAL position, which is the
     * sqlite3_open_v2 shape and the only one where the cursor's skip actually
     * runs. `extern_out_rewrites_return` above has the out LAST, where every
     * argument is placed before an out is ever met. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "extern_out_mid_position"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "extern_out_several"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_out_coroutine_refused",
                          "cannot carry an 'Out[T]' parameter"));
}

/* `@extern` handle VIEWS (a bodied starred-name struct): reads resolve as
 * int/float/str; writes, container fields, `T **`, methods and construction
 * are each refused with a message naming the rule. The runtime halves (a
 * None-handle read faults; the two backends agree on the layout) are pinned
 * by test_lang_vm's extern_view_none_read and the extern_view.velo parity
 * example respectively — a type check cannot see either. */
static void
test_tc_extern_view(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "extern_view_reads"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_write_refused",
                                            "read-only"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_bad_field_type",
                                            "must be a fixed-width type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_plain_int",
                                            "must be a fixed-width type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_plain_float",
                                            "must be a fixed-width type"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_refined_str",
                                            "must be a fixed-width type"));
    /* D3 (gitea #569 S3): the native (transparent) struct refuses a plain
     * int / float field too, with a hint naming a width. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_struct_plain_int",
                          "field 'w' of native '@extern' struct 'WHInt': "
                          "'int' names no C member width -- declare one, "
                          "e.g. 'i32' or 'i64'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_struct_plain_float",
                          "field 'y' of native '@extern' struct 'P': "
                          "'float' names no C member width -- declare one, "
                          "e.g. 'f64' or 'f32'"));
    /* A refinement names no C width (gitea #569 S2 review). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_refined_param",
                          "parameter 'x': a refinement or alias of int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_refined_return",
                                            "is a refinement or alias of int"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "extern_refined_out",
                                            "'Out[T]' parameter 'o': a "
                                            "refinement or alias of int / "
                                            "float names no C width"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_double_star",
                                            "one '*' only"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_methods_refused",
                                            "cannot have methods"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_view_ctor_refused",
                                            "cannot construct"));
}

/* `bool` at the `@extern` boundary (T-BOOL): admitted in both positions
 * (the int-width C boolean); Out[bool] keeps the narrow out set. The
 * runtime halves — glibc's isalpha(65) returning 1024 must read as True
 * on BOTH backends, direct-comparison positions included — are pinned
 * by examples/extern_bool.velo (parity) and the dispatched twin
 * extern_complex_bool.velo (the future's 8-byte payload against a
 * 1-byte bool destination — the width-agnostic read). */
static void
test_tc_extern_bool(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "extern_bool_boundary"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_bool_out_refused",
                                            "'Out[T]' takes a scalar"));
}

/* `Emit[T]` (GI 7a): the callback-slot marker — pair-shape acceptance
 * and each structural refusal with its own message. The runtime halves
 * are the gi_emit_ticks system row (the live GLib round trip) and the
 * emit_register emission row. */
static void
test_tc_extern_emit(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "extern_emit_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_outside_extern",
                                            "only valid as an '@extern'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_str_refused",
                                            "takes exactly 'int'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_dispatch_refused",
                                            "cannot cross a runtime="));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_u8_buf_complex_refused",
                                            "writable 'Array' argument"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_u8_buf_noreturn_refused",
                                            "writable 'Array' argument"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_types("typecheck", "extern_u8_buf_inline_ok"));
    /* gitea #426 DEC-CUDA-4 (a): the uncounted Array[T] shape. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "extern_array_ptr_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_array_ptr_complex_refused",
                          "writable 'Array' argument cannot cross a "
                          "runtime= dispatch"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_array_ptr_tensor_refused",
                          "an '@extern' array is 'Array[T]' (rank 1, by "
                          "address"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_array_ptr_fixed_refused",
                          "an 'Array[T, N]' argument passes there"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "extern_array_ptr_return_refused"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_with_out_refused",
                                            "cannot share an '@extern'"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_two_refused",
                                            "one 'Emit[T]' parameter"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types("typecheck", "extern_emit_bare_chan_refused"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_c_arity_overflow",
                                            "TWO C slots"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_cast_without_emit",
                                            "has no Emit parameter"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_cast_on_struct",
                                            "not a struct"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_cast_on_coroutine",
                                            "no emit_cast="));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "extern_emit_cast_empty",
                                            "must not be empty"));
}

/* A struct pattern over an `@extern` handle (a view or an opaque one) is
 * refused by name on both checker entry points. */
static void
test_extern_view_struct_pattern_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_view_struct_pattern_rejected",
                          "a struct pattern cannot match the '@extern' handle "
                          "'Lconv'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "extern_view_struct_pattern_rejected",
                           "a struct pattern cannot match the '@extern' handle "
                           "'Lconv'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "extern_opaque_struct_pattern_rejected",
                          "cannot match the opaque '@extern' handle 'CFile'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "extern_opaque_struct_pattern_rejected",
                           "cannot match the opaque '@extern' handle 'CFile'"));
}

/* gitea #2140: an `@extern` key's content is written into the emitted C
 * outside a string literal, so it may be only the C text it names. */
static void
test_extern_keys_hold_c_text(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"extern_name_c_text_refused", "name= must be a C identifier"},
        {"extern_struct_name_c_text_refused",
         "name= of a struct must be a C type spelling"},
        {"extern_header_newline_refused", "header= must be \"<path>\""},
        {"extern_header_escape_refused", "header= must be \"<path>\""},
        {"extern_header_half_angle_refused", "header= must be \"<path>\""},
        {"extern_free_c_text_refused", "free= must be a C identifier"},
        {"extern_array_len_c_text_refused",
         "array_len= must be a C identifier"},
        {"extern_emit_cast_c_text_refused",
         "emit_cast= must be a C type spelling"},
        {"extern_module_c_text_refused", "module= must be a C identifier"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "extern_c_text_ok"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_extern_out);
    RUN_TEST(test_tc_extern_view);
    RUN_TEST(test_tc_extern_bool);
    RUN_TEST(test_tc_extern_emit);
    RUN_TEST(test_tc_error_native_arity);
    RUN_TEST(test_tc_extern);
    RUN_TEST(test_native_binding_is_validated);
    RUN_TEST(test_extern_bodied_is_rejected);
    RUN_TEST(test_export_signature_is_validated);
    RUN_TEST(test_extern_view_struct_pattern_rejected);
    RUN_TEST(test_extern_keys_hold_c_text);
    return UNITY_END();
}
