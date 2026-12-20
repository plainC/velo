/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_diagnostics_entry.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * diagnostics (notes, unknown names), main entry rules and fixpoint/idempotence
 * probes.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/diagnostics_entry.velo, the shared helpers in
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
test_tc_error_native_bad_arg(void)
{
    /* The native table's ARG-KIND check (VELO_NAT_ARG_NUMBER): abs preserves
     * kind so `float x = abs(3)` is fine, but abs("x") is not. Same reason as
     * the arity pair — these have to stay on a surviving builtin. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_native_bad_arg_1"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "error_native_bad_arg_2"));
}

/* The entry `main` must return a by-value escapable result — int/float/bool/
 * char/an enum/None. Every by-reference return (str/list/dict/… AND a struct/
 * protocol/sum, even a nullable one that is None) is a compile-time error: a
 * heap pointer into the top-level task's freed arena cannot escape. An ENUM is
 * allowed (its integer value escapes). */
void
test_tc_main_return_type(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "main_returns_str_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "main_returns_list_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "main_returns_dict_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "main_returns_struct_rejected"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "main_returns_enum_ok"));
}

void
test_tc_bad_call_arg_type(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "bad_call_arg_type"));
}

void
test_tc_bad_return_type(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "bad_return_type"));
}

void
test_tc_unknown_type_name(void)
{
    /* `str` is not a value type yet. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "unknown_type_name"));
}

/* ---- name errors (VELO_ERROR_LANG_NAME) --------------------------------- */

void
test_tc_unbound_name(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case("typecheck", "unbound_name"));
}

void
test_tc_task_reflection(void)
{
    /* `<taskname>.__flags__` is int; `.__name__`/`.__doc__` are str (dunders).
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "task_reflection_1"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "task_reflection_2"));
    /* Forward reference: main may reflect a task defined after it (two-pass).
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "task_reflection_3"));
    /* An unknown reflection attribute is a type error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "task_reflection_4"));
    /* A local shadows the task name — then `.field` is struct access, not
     * reflection (here x is an int, so field access is rejected as non-struct).
     */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case("typecheck", "task_reflection_5"));
}

/* A note does not mask a real error, and promoting notes does not swallow one:
 * the check still fails with the TYPE ERROR's code, and the list carries both
 * diagnostics so a driver reports both. (A promoted note shares the type
 * error's code, so a caller cannot tell them apart by code alone — which is why
 * the error goes into the list rather than being inferred from a count.) */
void
test_tc_note_does_not_mask_an_error(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "docstring_missing_and_type_error",
                                        &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[1].severity);
    /* The real fault, not the lint. */
    TEST_ASSERT_EQUAL_STRING("cannot assign str to 'x' of type int",
                             diags.items[1].msg);
    velo_lang_diag_list_destroy(&diags);

    /* Same under --notes-as-errors: the note now reports as an error too, but
     * the genuine error is still there and still reported. */
    const velo_lang_diag_policy_t notes = {.notes_as_errors = true};
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "docstring_missing_and_type_error",
                                        &diags, &notes));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR,
                          velo_lang_diag_severity(&diags.items[0], &notes));
    TEST_ASSERT_EQUAL_STRING("cannot assign str to 'x' of type int",
                             diags.items[1].msg);
    velo_lang_diag_list_destroy(&diags);
}

/* THE LINT IS GENERAL: any expression statement that can do nothing — no
 * effect, no fault — is dead, because its value is computed and thrown away and
 * `pass` is how a block is left deliberately empty. The highest-value catch is
 * `x == 1` typed where `x = 1` was meant, which gets its own message. */
void
test_tc_dead_expression_statement(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "dead_expression_statements", &diags, NULL));
    /* `42`, `x`, `x + 1`, `not (x > 0)`, `x < 2 < 3` (a CHAIN). */
    TEST_ASSERT_EQUAL_size_t(5, diags.count);
    for (size_t i = 0; i < diags.count; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[i].severity);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[i].msg, "no effect"),
                                     diags.items[i].msg);
    }
    velo_lang_diag_list_destroy(&diags);

    /* `x == 1` typed where `x = 1` was meant, on each of the three assignable
     * forms — a name, a FIELD, an ELEMENT. The last two are not effect-free
     * (they can raise), and that is fine: this note only claims the
     * comparison's RESULT is discarded, which is true either way. They are also
     * the shapes where the typo is hardest to see. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "comparison_typo_statements", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(3, diags.count);
    for (size_t i = 0; i < diags.count; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[i].severity);
        TEST_ASSERT_NOT_NULL_MESSAGE(
            strstr(diags.items[i].msg, "did you mean '='"), diags.items[i].msg);
    }
    velo_lang_diag_list_destroy(&diags);
}

/* The lint's claim ("has no effect") must be TRUE, so it is deliberately
 * conservative: an expression that can FAULT is not a no-op — it can abort the
 * program — so an index, a field read, and division/modulo are left alone even
 * though as statements they are equally pointless. A call is never flagged: it
 * can do anything. */
void
test_tc_live_expression_statement(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_diags("typecheck", "live_expression_statements", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);

    /* The RAISING operators are not only the divisions: `**` rejects a negative
     * exponent on an int base, and `<<` / `>>` reject a shift outside [0, 63].
     * Each aborts the program, so none of them may be called effect-free. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_diags("typecheck",
                                        "raising_operators_are_not_dead",
                                        &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

void
test_tc_unknown_function(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case("typecheck", "unknown_function"));
}

/* The fully-static gate (recording checker): a value expression that resolves
 * to no concrete static type is a hard error rather than a silently boxed
 * value. */
void
test_tc_fully_static_gate(void)
{
    /* An unannotated task whose returns disagree has no single static return
     * type — rejected (annotate it or unify under a sum type). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_strict("task f(n: int):\n    \"\"\"d\"\"\"\n    if n > 0:\n"
                  "        return 1\n    return \"x\"\n\n"
                  "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
    /* A recursive unannotated task still infers its return and is accepted (the
     * provisional-pass carve-out must not flag the self-call). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_strict(
            "task fib(n: int):\n    \"\"\"d\"\"\"\n    if n < 2:\n"
            "        return n\n    return fib(n - 1) + fib(n - 2)\n\n"
            "task main() -> int:\n    \"\"\"d\"\"\"\n    return fib(10)\n"));
    /* Mutual recursion with no concrete return anywhere is genuinely
     * un-inferrable — the fixpoint leaves both TY_ANY, and Pass 2 rejects. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_strict("task a(n: int):\n    \"\"\"d\"\"\"\n    return b(n)\n\n"
                  "task b(n: int):\n    \"\"\"d\"\"\"\n    return a(n)\n\n"
                  "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n"));
}

/* An unannotated task with more than TC_MAX_PARAMS (16) parameters is rejected
 * in Pass 1 (signature collection). The return-inference pre-pass must not then
 * run on that malformed, half-built signature — regression: it read past
 * params[] and crashed. Must return a clean type error, not SEGV. */
void
test_tc_too_many_params_no_crash(void)
{
    char src[512];
    int n = snprintf(src, sizeof src, "task big(");
    for (int i = 0; i < 17; i++) {
        n += snprintf(src + n, sizeof src - (size_t)n, "%sp%d: int",
                      i == 0 ? "" : ", ", i);
    }
    snprintf(src + n, sizeof src - (size_t)n,
             "):\n    \"\"\"d\"\"\"\n    return p0\n\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc_strict(src));
}

/* THE ENTRY RULE: `main()`, `main(args: str)` (EMB5), or `main(args:
 * List[str])` (gitea #125), and nothing else.
 *
 * The accepted arms are the load-bearing ones, and they are not symmetrical
 * with the refusals: whatever this admits, TWO BACKENDS then fill without
 * re-checking (vm.c binds the entry frame's slot 0; codegen.c emits a
 * member and a prologue). A rule that let a second parameter, a wrong-typed
 * one, or a `*args` through would hand each of them a shape written for
 * exactly a `str` or a `List[str]` — the VM's half of which used to be a
 * measured SEGFAULT (str) / is untested for a fabricated shape (list),
 * which is why the guard exists at all.
 *
 * The refusals are pinned BY MESSAGE so both halves of the diagnostic
 * survive: it must name the two legal forms (a reader whose `main(argv:
 * List[int])` was rejected needs to know `main(args: str)` and `main(args:
 * List[str])` both exist) AND keep pointing at the sys module, which is
 * where a program wanting the ENVIRONMENT actually gets it. */
static void
test_tc_main_entry_signature(void)
{
    /* Accepted: both parameter forms. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "main_args_str_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "main_args_list_ok"));
    /* Refused, each for its own reason — and every one of them names both
     * legal forms, which is what `main(args: str)` in the message proves. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_takes_params", "main(args: str)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_takes_params", "sys module"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "main_args_wrong_type",
                                            "main(args: str)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_two_params", "main(args: str)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_args_default", "main(args: str)"));
}

/* gitea #605 (user ruling 2026-10-16): the entry `main` is never called,
 * spawned, or taken as a value -- one rule, so both backends reject the same
 * programs (the VM used to run a call to `main` as a nested frame and recurse
 * on `spawn main()` until the registry filled; native declined both). Pinned
 * by message: the call and spawn share the call-site arm, the value its own.
 * The accepted rows prove the rule keys on the ENTRY (mod 0, top-level), not
 * the spelling: a method named `main` stays callable (an imported module's
 * own `main` is pinned in test_lang_loader). */
static void
test_tc_main_not_callable(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_called_rejected",
                          "the entry 'main' cannot be called or spawned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_self_call_rejected",
                          "the entry 'main' cannot be called or spawned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_spawned_rejected",
                          "the entry 'main' cannot be called or spawned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_as_value_rejected",
                          "the entry 'main' cannot be used as a value"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "main_named_method_ok"));
}

/* `@module_task`: an entry beside `main`, refused the same way on both
 * backends, because the one checker refuses it. */
static void
test_tc_module_task_rules(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "module_task_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "module_task_macro",
                                            "a macro is expanded away"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_called_rejected",
                          "the module task 'g' cannot be called or spawned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_spawned_rejected",
                          "the module task 'g' cannot be called or spawned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_as_value_rejected",
                          "the module task 'g' cannot be used as a value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_bad_params",
                          "the module task 'g' takes no parameters"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_bad_return",
                          "the entry task 'g' may only return"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_on_main",
                          "'main' is already the module's entry"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_private", "a leading `_`"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_generator",
                          "a generator has no single result"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "module_task_export",
                          "`@export` is the other packaging"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck", "module_task_bodyless",
                                            "a body-less task"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "module_task_takes_no_args",
                                            "takes exactly 0 arguments"));
}

/* The entry rule's OTHER axis (gitea #125): a fallible main's RETURN — `->
 * T ! E` — holds `T` to the SAME by-value-scalar rule main_return_cannot_
 * escape always applied to a bare `-> T`. `str` is refused whether or not
 * it is wrapped in `! E`; `int` is accepted either way. Pinned by message
 * (not just by error code) so a refusal that started naming the wrong
 * offending type — the whole `T ! E` instead of `T` — would be caught: the
 * message must name `str`, never the union. */
static void
test_tc_main_fallible_return(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_types("typecheck", "main_fallible_int_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "main_fallible_ok_escapes", "a 'str'"));
    /* NOT "str ! EntryStrErr" — see this test's own doc. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "main_fallible_ok_escapes",
                                            "bare or "
                                            "as '! E'"));
}

/* gitea #889/#981: a channel whose element nothing names is refused at its
 * binding (or inferred return), as `xs = []` is, and so is a generic
 * construction's Chan() only the expected type could name (inference from the
 * expected type is gitea #982); ask/reply's empty literal takes its request
 * channel's slot type (the Debug stamp audit aborted each). */
void
test_tc_chan_hole_named_or_refused(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "hole_chan_binding_refused",
                          "a channel needs a concrete element type — "
                          "annotate it (e.g. `t: Chan[int] = Chan(...)`)"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "hole_chan_nested_binding_refused",
                          "a channel inside this value has no element type"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "hole_chan_return_refused",
                          "cannot infer the element type of the channel task "
                          "'mk' returns"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "hole_generic_ctor_chan_from_expected_refused",
                          "cannot infer type parameter 'T' of 'Box' from this "
                          "untyped argument"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "hole_generic_ctor_chan_refused_in_inferred_task",
                          "cannot infer type parameter 'T' of 'Box' from this "
                          "untyped argument"));
    /* A type-check pin only: the native backend declines `ask` in a Domain
     * body, so no parity case runs it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "hole_ask_reply_take_the_slot"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_error_native_bad_arg);
    RUN_TEST(test_tc_main_return_type);
    RUN_TEST(test_tc_bad_call_arg_type);
    RUN_TEST(test_tc_bad_return_type);
    RUN_TEST(test_tc_unknown_type_name);
    RUN_TEST(test_tc_unbound_name);
    RUN_TEST(test_tc_task_reflection);
    RUN_TEST(test_tc_dead_expression_statement);
    RUN_TEST(test_tc_live_expression_statement);
    RUN_TEST(test_tc_note_does_not_mask_an_error);
    RUN_TEST(test_tc_unknown_function);
    RUN_TEST(test_tc_fully_static_gate);
    RUN_TEST(test_tc_too_many_params_no_crash);
    RUN_TEST(test_tc_main_entry_signature);
    RUN_TEST(test_tc_main_not_callable);
    RUN_TEST(test_tc_module_task_rules);
    RUN_TEST(test_tc_main_fallible_return);
    RUN_TEST(test_tc_chan_hole_named_or_refused);
    return UNITY_END();
}
