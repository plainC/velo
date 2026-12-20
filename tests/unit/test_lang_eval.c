/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_eval.c
 * @brief VM unit tests over the eval-corpus cases (tests/lang_cases/eval.velo).
 *
 * Most cases drive the end-to-end path velo_lang_run_source_vm, which lowers
 * the entry task onto a real Velo task and runs it on an engine — so `sleep`
 * parks on a real timer and `with Domain()`/`spawn` exercise a real nursery
 * join.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h"

#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "unity.h"

void
setUp(void)
{
    /* Each run_source spins up its own scheduler; reset the global id counter
     * so repeated tests stay at low ids. */
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* Run @p src0's @p entry task (NULL = sole task), prepending a module docstring
 * (now mandatory) so the corpus stays terse. */
/* Run a COMPLETE @p src (module docstring present) from @p entry (NULL = main).
 */
static velo_error_code_t
run_src(const char *src, const char *entry, velo_lang_cell_t *out,
        velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = velo_lang_cell_none();
    }
    return velo_lang_run_source_vm(src, strlen(src), entry, out, diag);
}

static velo_error_code_t
run_entry(const char *src0, const char *entry, velo_lang_cell_t *out,
          velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = velo_lang_cell_none(); /* defined even on the OOM early-return */
    }
    char *src = malloc(strlen(src0) + 12);
    if (src == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    sprintf(src, "\"\"\"m\"\"\"\n%s", src0);
    velo_error_code_t rc = run_src(src, entry, out, diag);
    free(src);
    return rc;
}

static velo_error_code_t
run(const char *src, velo_lang_cell_t *out, velo_lang_eval_diag_t *diag)
{
    return run_entry(src, NULL, out, diag);
}

/* Run a case from tests/lang_cases/<group>.velo (complete source) from main. */
static velo_error_code_t
eval_case(const char *group, const char *name, velo_lang_cell_t *out,
          velo_lang_eval_diag_t *diag)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_error_code_t rc = run_src(src, NULL, out, diag);
    free(src);
    return rc;
}

/* ========================================================================== */
/* Values via the real-task path                                             */
/* ========================================================================== */

void
test_int_arithmetic(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "int_arithmetic", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

void
test_precedence(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "precedence", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(14, v.as.i);
}

void
test_let_and_use(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "let_and_use", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(25, v.as.i);
}

void
test_compound_assignment(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "compound_assignment", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_int_arithmetic_stays_int(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, eval_case("eval", "int_arithmetic_stays_int", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_true_division_is_float(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, eval_case("eval", "true_division_is_float", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, v.tag);
    TEST_ASSERT_EQUAL_FLOAT(3.5f, (float)v.as.f);
}

void
test_float_coercion(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "float_coercion", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, v.tag);
    TEST_ASSERT_EQUAL_FLOAT(3.5f, (float)v.as.f);
}

void
test_modulo(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, eval_case("eval", "modulo", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_unary_minus(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "unary_minus", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(-5, v.as.i);
}

void
test_comparison_and_bool(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "comparison_and_bool_1", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, v.tag);
    TEST_ASSERT_TRUE(v.as.b);

    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "comparison_and_bool_2", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, v.tag);
    TEST_ASSERT_TRUE(v.as.b);
}

void
test_fall_off_end_is_none(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "fall_off_end_is_none", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, v.tag);
}

void
test_named_task_selected(void)
{
    const char *src = "task helper():\n    \"\"\"d\"\"\"\n    return 1\n"
                      "task main():\n    \"\"\"d\"\"\"\n    return 2\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "helper", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

/* ========================================================================== */
/* Direct (no-scheduler) evaluation                                          */
/* ========================================================================== */

void
test_eval_task_direct(void)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    const char *src = "\"\"\"m\"\"\"\ntask main():\n    \"\"\"d\"\"\"\n"
                      "    a: int = 3\n    return a * 7\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_run_vm(prog, NULL, &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* ========================================================================== */
/* Lists, for, len, indexing, calls (P2.x)                                    */
/* ========================================================================== */

void
test_list_len(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "list_len", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_list_index(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "list_index", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(20, v.as.i);
}

void
test_for_sums_a_list(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "for_sums_a_list", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(60, v.as.i);
}

void
test_user_task_call(void)
{
    const char *src =
        "task add(a: int, b: int) -> int:\n    \"\"\"d\"\"\"\n    return a + "
        "b\n"
        "task main():\n    \"\"\"d\"\"\"\n    return add(2, 40)\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_compute_average_runs(void)
{
    /* The headline P2.x program: lists + for + len + a user call + division. */
    const char *src =
        "task average(data: List[float]) -> float:\n    \"\"\"d\"\"\"\n"
        "    total: float = 0.0\n"
        "    for val: float in data:\n"
        "        total += val\n"
        "    return total / len(data)\n"
        "task main():\n    \"\"\"d\"\"\"\n"
        "    return average([10.0, 20.0, 30.0])\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, v.tag);
    TEST_ASSERT_EQUAL_FLOAT(20.0f, (float)v.as.f);
}

/* ========================================================================== */
/* sleep (P3): cooperative timer-park + resume                                */
/* ========================================================================== */

void
test_sleep_then_return(void)
{
    /* The task parks on a real timer and the engine resumes it at the next
     * statement, returning 7. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "sleep_then_return", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_sleep_preserves_env_across_resume(void)
{
    /* A binding made before the sleep must survive the park/resume boundary. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        eval_case("eval", "sleep_preserves_env_across_resume", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(15, v.as.i);
}

/* A park in a LOOP BODY: the `sleep` suspends on each iteration, the loop
 * resumes, and `n` survives both parks — 1 + 2 = 3. The SUM is the assertion;
 * a constant return would hold even if the body never ran. */
void
test_for_body_sleep_parks_each_iteration(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        eval_case("eval", "for_body_sleep_parks_each_iteration", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_sleep_zero_is_a_one_tick_park(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        eval_case("eval", "sleep_zero_is_a_one_tick_park", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

/* ========================================================================== */
/* Domain() / spawn (P3 step 2): structured concurrency + join               */
/* ========================================================================== */

void
test_domain_spawns_and_joins(void)
{
    /* The parent spawns children into the nursery and parks to join; reaching
     * the post-`with` return proves every child ran and reported (otherwise the
     * parent would block forever and never reach it). */
    const char *src = "task worker(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                      "    return n * 2\n"
                      "task main():\n    \"\"\"d\"\"\"\n"
                      "    with Domain() as d:\n"
                      "        spawn worker(1) inside d\n"
                      "        spawn worker(2) inside d\n"
                      "    return 42\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_env_survives_domain_join(void)
{
    /* A binding made before the `with` must survive the join park/resume. */
    const char *src = "task worker() -> int:\n    \"\"\"d\"\"\"\n"
                      "    return 1\n"
                      "task main():\n    \"\"\"d\"\"\"\n"
                      "    x: int = 7\n"
                      "    with Domain() as d:\n"
                      "        spawn worker() inside d\n"
                      "    return x\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_error_spawn_unknown_task(void)
{
    const char *src = "task main():\n    \"\"\"d\"\"\"\n"
                      "    with Domain() as d:\n"
                      "        spawn nope(1) inside d\n";
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          run_entry(src, "main", NULL, NULL));
}

void
test_error_spawn_arity(void)
{
    const char *src = "task worker(a: int, b: int) -> int:\n    \"\"\"d\"\"\"\n"
                      "    return a\n"
                      "task main():\n    \"\"\"d\"\"\"\n"
                      "    with Domain() as d:\n"
                      "        spawn worker(1) inside d\n";
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          run_entry(src, "main", NULL, NULL));
}

/* A `return` out of a Domain body was rejected until the escape-join landed;
 * it now emits the block's DOMAIN_JOIN before the RETURN and succeeds. */
void
test_domain_return_exits_block(void)
{
    const char *src = "task main():\n    \"\"\"d\"\"\"\n"
                      "    with Domain() as d:\n"
                      "        return 0\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", NULL, NULL));
}

void
test_error_spawn_outside_domain(void)
{
    const char *src = "task worker() -> int:\n    \"\"\"d\"\"\"\n"
                      "    return 1\n"
                      "task main():\n    \"\"\"d\"\"\"\n"
                      "    spawn worker() inside d\n";
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          run_entry(src, "main", NULL, NULL));
}

/* ========================================================================== */
/* Control flow: if / elif / else, while, boolean operators                  */
/* ========================================================================== */

void
test_if_elif_else(void)
{
    const char *src =
        "task classify(n: int):\n    \"\"\"d\"\"\"\n"
        "    if n < 0:\n        return 0 - 1\n"
        "    elif n == 0:\n        return 0\n"
        "    else:\n        return 1\n\n"
        "task main():\n    \"\"\"d\"\"\"\n    return classify(5)\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_while_loop(void)
{
    /* iterative factorial 5! = 120 */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "while_loop", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(120, v.as.i);
}

void
test_boolean_and_or_not(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "boolean_and_or_not_1", &v, NULL));
    TEST_ASSERT_TRUE(v.as.b);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "boolean_and_or_not_2", &v, NULL));
    TEST_ASSERT_TRUE(v.as.b);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "boolean_and_or_not_3", &v, NULL));
    TEST_ASSERT_TRUE(v.as.b);
}

void
test_boolean_short_circuit(void)
{
    /* `false and (1/0 == 0)` must not evaluate the div-by-zero RHS. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "boolean_short_circuit", &v, NULL));
    TEST_ASSERT_FALSE(v.as.b);
}

void
test_truthy_condition(void)
{
    /* Value-truthiness: a nonzero int is truthy in a condition, and `a or b`
     * yields the operand value (0 is falsy -> b). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "truthy_condition_1", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(2, v.as.i);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          eval_case("eval", "truthy_condition_2", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_ackermann(void)
{
    /* The language is now real: Ackermann (modest depth). ack(2,3)=9,
     * ack(3,3)=61. */
    const char *src = "task ack(m: int, n: int):\n    \"\"\"d\"\"\"\n"
                      "    if m == 0:\n        return n + 1\n"
                      "    if n == 0:\n        return ack(m - 1, 1)\n"
                      "    return ack(m - 1, ack(m, n - 1))\n\n"
                      "task main():\n    \"\"\"d\"\"\"\n    return ack(3, 3)\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_entry(src, "main", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(61, v.as.i);
}

/* ========================================================================== */
/* Runtime errors                                                            */
/* ========================================================================== */

void
test_error_call_arity(void)
{
    const char *src = "task f(a: int):\n    \"\"\"d\"\"\"\n    return a\n"
                      "task main():\n    \"\"\"d\"\"\"\n    return f()\n";
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          run_entry(src, "main", NULL, NULL));
}

void
test_error_len_non_list(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          eval_case("eval", "error_len_non_list", NULL, NULL));
}

void
test_error_index_out_of_range(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        eval_case("eval", "error_index_out_of_range", NULL, NULL));
}

void
test_error_unknown_function(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        eval_case("eval", "error_unknown_function", NULL, NULL));
}

void
test_error_returning_list_rejected(void)
{
    /* A list result would dangle once the run's pool is freed, so it is
     * rejected. A list is NON-nullable (never None), so the entry `main`
     * returning one is now a COMPILE-TIME error (the checker). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        eval_case("eval", "error_returning_list_rejected", NULL, NULL));
}

void
test_error_returning_sum_rejected(void)
{
    /* A sum is a by-reference value that cannot escape the top-level task's
     * freed arena, so a sum-returning `main` is a COMPILE-TIME error (option i:
     * main may only return int/float/bool/enum/None). eval_case runs `main`, so
     * this is the checker rejection; the VM's value-based runtime check
     * survives for a non-main entry (test_vm_sum_top_level_result_rejected). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        eval_case("eval", "error_returning_sum_rejected", NULL, NULL));
}

void
test_error_division_by_zero(void)
{
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        eval_case("eval", "error_division_by_zero", NULL, &diag));
}

void
test_error_unbound_name(void)
{
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          eval_case("eval", "error_unbound_name", NULL, &diag));
}

void
test_error_type_mismatch(void)
{
    /* None is not a number (bool now is, so `true + 1` is valid). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          eval_case("eval", "error_type_mismatch", NULL, NULL));
}

void
test_error_unsupported_string(void)
{
    /* A str result would dangle once the run's pool is freed. A str is
     * NON-nullable (never None), so the entry `main` returning one is now a
     * COMPILE-TIME error (the checker), not a runtime one. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        eval_case("eval", "error_unsupported_string", NULL, NULL));
}

void
test_error_no_such_task(void)
{
    const char *src = "task main():\n    \"\"\"d\"\"\"\n    return 0\n";
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          run_entry(src, "nope", NULL, &diag));
}

void
test_error_ambiguous_entry(void)
{
    /* Two tasks and a NULL name: no sole entry, so the run fails. */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        eval_case("eval", "error_ambiguous_entry", NULL, &diag));
}

void
test_lex_error_propagates(void)
{
    /* 3-space indent: lexing error surfaces through run_source. */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_INDENT,
        eval_case("eval", "lex_error_propagates", NULL, &diag));
    TEST_ASSERT_EQUAL_UINT(4, diag.line);
}

void
test_unknown_str_escape_is_a_compile_error(void)
{
    /* gitea #484: "\x00" used to silently be the 3 chars x00 (it is the
     * `\xHH` escape since gitea #662); an unknown escape like "\q00" is
     * refused at the backslash (line 4, col 18). */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_SYNTAX,
                          eval_case("eval", "unknown_str_escape", NULL, &diag));
    TEST_ASSERT_EQUAL_UINT(4, diag.line);
    TEST_ASSERT_EQUAL_UINT(18, diag.col);
}

void
test_unknown_char_escape_is_a_compile_error(void)
{
    /* gitea #495: '\0' used to silently be the char '0'. */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_SYNTAX,
        eval_case("eval", "unknown_char_escape", NULL, &diag));
    TEST_ASSERT_EQUAL_UINT(4, diag.line);
    TEST_ASSERT_EQUAL_UINT(16, diag.col);
}

void
test_null_args_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_run_vm(NULL, NULL, NULL, NULL, NULL));
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_int_arithmetic);
    RUN_TEST(test_precedence);
    RUN_TEST(test_let_and_use);
    RUN_TEST(test_compound_assignment);
    RUN_TEST(test_int_arithmetic_stays_int);
    RUN_TEST(test_true_division_is_float);
    RUN_TEST(test_float_coercion);
    RUN_TEST(test_modulo);
    RUN_TEST(test_unary_minus);
    RUN_TEST(test_comparison_and_bool);
    RUN_TEST(test_fall_off_end_is_none);
    RUN_TEST(test_named_task_selected);

    RUN_TEST(test_eval_task_direct);

    RUN_TEST(test_list_len);
    RUN_TEST(test_list_index);
    RUN_TEST(test_for_sums_a_list);
    RUN_TEST(test_user_task_call);
    RUN_TEST(test_compute_average_runs);

    RUN_TEST(test_error_call_arity);
    RUN_TEST(test_error_len_non_list);
    RUN_TEST(test_error_index_out_of_range);
    RUN_TEST(test_error_unknown_function);
    RUN_TEST(test_error_returning_list_rejected);
    RUN_TEST(test_error_returning_sum_rejected);

    RUN_TEST(test_sleep_then_return);
    RUN_TEST(test_sleep_preserves_env_across_resume);
    RUN_TEST(test_for_body_sleep_parks_each_iteration);
    RUN_TEST(test_sleep_zero_is_a_one_tick_park);

    RUN_TEST(test_domain_spawns_and_joins);
    RUN_TEST(test_env_survives_domain_join);
    RUN_TEST(test_error_spawn_unknown_task);
    RUN_TEST(test_error_spawn_arity);
    RUN_TEST(test_domain_return_exits_block);
    RUN_TEST(test_error_spawn_outside_domain);

    RUN_TEST(test_if_elif_else);
    RUN_TEST(test_while_loop);
    RUN_TEST(test_boolean_and_or_not);
    RUN_TEST(test_boolean_short_circuit);
    RUN_TEST(test_truthy_condition);
    RUN_TEST(test_ackermann);

    RUN_TEST(test_error_division_by_zero);
    RUN_TEST(test_error_unbound_name);
    RUN_TEST(test_error_type_mismatch);
    RUN_TEST(test_error_unsupported_string);
    RUN_TEST(test_error_no_such_task);
    RUN_TEST(test_error_ambiguous_entry);
    RUN_TEST(test_lex_error_propagates);
    RUN_TEST(test_unknown_str_escape_is_a_compile_error);
    RUN_TEST(test_unknown_char_escape_is_a_compile_error);
    RUN_TEST(test_null_args_rejected);

    return UNITY_END();
}
