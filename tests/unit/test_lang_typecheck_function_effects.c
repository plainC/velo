/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_function_effects.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * function effects, `parks` and `mutates` on function types
 * (docs/function-effects-design.md).
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/function_effects.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/parser.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load_src */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The written spelling (DEC-FX-1): the words parse in either order, render
 * in one, and order the types pure <= parks <= parks mutates with the
 * positions (and a container's element) invariant. */
static void
test_tc_function_effects_spelled(void)
{
    static const struct {
        const char *name;
        const char *want;
        int line;
    } rows[] = {
        {"fx_spelled_render_canonical",
         "cannot assign (int) parks mutates -> int to 'g' of type (int) -> "
         "int",
         6},
        {"fx_spelled_parks_into_pure",
         "cannot assign (int) parks -> int to 'g' of type (int) -> int", 5},
        {"fx_sock_write_parks",
         "cannot assign (Socket) parks -> int to 'g' of type (Socket) -> int",
         10},
        {"fx_spelled_mutates_into_parks",
         "cannot assign (int) parks mutates -> int to 'g' of type (int) "
         "parks -> int",
         5},
        {"fx_spelled_element_invariant",
         "cannot assign List[(int) -> int] to 'gs' of type List[(int) parks "
         "-> int]",
         6},
        {"fx_nested_position_invariant",
         "cannot assign ((int) -> int) -> int to 'g' of type ((int) parks -> "
         "int) -> int",
         6},
        /* The joins: a ternary takes the union, a flow join the containing
         * side, and incomparable sets poison the name. */
        {"fx_join_ternary_narrow",
         "cannot assign (int) parks mutates -> int to 'h' of type (int) "
         "parks -> int",
         6},
        {"fx_join_flow_poisoned", "'f' has no single type here", 10},
        {"fx_join_flow_widened",
         "cannot assign (int) parks -> int to 'g' of type (int) -> int", 10},
        {"fx_generic_fewer_effects",
         "an earlier call instantiated generic 'apply' with a function of "
         "fewer effects; this function does not fit it (call the parking / "
         "mutating one first)",
         11},
        {"fx_generic_fewer_mut",
         "an earlier call instantiated generic 'apply' with fewer `mut` "
         "parameters; this function does not fit it (call the mutating one "
         "first)",
         15},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, rows[i].want, rows[i].line),
            rows[i].name);
    }
    /* The accepting half: the widening direction, either word order, a
     * `@typeof` spelling the effects (and the `mut` positions) back, and
     * `parks` / `mutates` as a field, a parameter and a local. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("fx_spelled_widen_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("fx_typeof_keeps_mut", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_loop_type_keeps_effects", NULL, 0));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("fx_join_ternary_ok", NULL, 0));
    /* A folded `@typeof` / `@for` type is re-read by every later check of
     * the same tree (a backend's): it must spell the effects and the `mut`
     * positions back. */
    assert_check_is_idempotent("typecheck", "fx_spelled_widen_ok");
    assert_check_is_idempotent("typecheck", "fx_typeof_keeps_mut");
    assert_check_is_idempotent("typecheck", "fx_loop_type_keeps_effects");
}

/* An effect word written twice is the PARSER's refusal. */
static void
test_tc_function_effects_written_twice(void)
{
    char *src = velo_case("typecheck", "fx_spelled_twice");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, &diag));
    TEST_ASSERT_EQUAL_STRING("effect 'parks' written twice in a function type",
                             diag.error_msg);
    TEST_ASSERT_EQUAL_INT(4, diag.error_line);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* INFERRED effects (FX1): every refusal names the value's inferred set, the
 * exact message and the line it lands on. */
static void
test_tc_function_effects_inferred(void)
{
    static const struct {
        const char *name;
        const char *want;
        int line;
    } rows[] = {
        {"fx_lambda_parks_into_pure_local",
         "cannot assign (int) parks -> int to 'f' of type (int) -> int", 10},
        /* gitea #920: refused at the store, before any dunder runs it. */
        {"fx_lambda_mutates_into_pure_field",
         "field 'f' of 'S' expects (int) -> int, got (int) mutates -> int", 20},
        {"fx_lambda_appends_capture",
         "cannot assign (int) mutates -> None to 'f' of type (int) -> None", 6},
        {"fx_lambda_mut_self_on_capture",
         "cannot assign () mutates -> int to 'f' of type () -> int", 13},
        {"fx_lambda_capture_to_value_mut_position",
         "cannot assign () mutates -> None to 'f' of type () -> None", 11},
        {"fx_task_value_parks_into_pure_param",
         "argument 'f' of 'apply' expects (int) -> int, got (int) parks -> "
         "int",
         13},
        /* The lambda is typed before `later`'s body is read; only the
         * settled stamp sees its park. */
        {"fx_forward_task_parks",
         "cannot assign (int) parks -> int to 'f' of type (int) -> int", 6},
        {"fx_chained_values_park",
         "cannot assign () parks -> int to 'k' of type () -> int", 7},
        {"fx_dunder_calls_parking_local",
         "'__str__' cannot suspend (calls 'g', a function value that parks) "
         "— it runs where nothing can resume it",
         14},
        /* The two dunder arms through a field whose type spells the
         * effect (gitea #920's shape, once it can be written). */
        {"fx_dunder_calls_mutating_field",
         "dunder '__str__' is read-only: it calls 'self.f', a function value "
         "that may mutate what it captured",
         10},
        {"fx_dunder_calls_parking_field",
         "'__str__' cannot suspend (calls 'self.f', a function value that "
         "parks) — it runs where nothing can resume it",
         13},
        {"fx_dunder_passes_mutating_field",
         "dunder '__str__' is read-only: it passes 'self.f', a function value "
         "that may mutate what it captured, to a call",
         13},
        {"fx_lambda_passes_mutating_closure",
         "cannot assign (int) mutates -> int to 'f' of type (int) -> int", 15},
        /* Twelve hops: past any fixed small bound on the settling copies. */
        {"fx_value_chain_long",
         "cannot assign () parks -> int to 'k' of type () -> int", 22},
        /* The stdlib needs no settling copy of its own, but a user value
         * reaching a parking stdlib task still parks. */
        {"fx_user_lambda_calls_stdlib_parking",
         "cannot assign (Chan[Event]) parks -> None to 'f'", 9},
        {"fx_user_takes_stdlib_parking_task",
         "cannot assign (Chan[Event], int) parks -> None to 'g'", 8},
        /* A recording-only rule judges by the settled type. */
        {"fx_defer_forward_parking",
         "a defer body cannot wait (calls 'g', a function value that parks)",
         7},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, rows[i].want, rows[i].line),
            rows[i].name);
    }
    /* The accepting half: pure values in pure slots, effectful values with
     * no annotated slot, a lambda over a pure parameter that stays pure
     * though another lambda of the program parks, and a `mutates` closure
     * in a field typed so. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("fx_pure_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("fx_mutating_field_ok", NULL, 0));
    /* A generic cloned at the settled type takes the parking lambda, at the
     * first check and at a backend's re-check of the same tree alike. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_generic_identity_parks_ok", NULL, 0));
    assert_check_is_idempotent("typecheck", "fx_generic_identity_parks_ok");
    /* A task an item macro generates is settled too (the program declares
     * a `@macro`, so the settling copies run). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_macro_generated_task_value_ok", NULL, 0));
    /* No effect refuses a settling copy, so an invariant element is
     * compared at its settled type. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_element_invariant_settled_ok", NULL, 0));
    /* A nested check (a procedural macro's code) leaves the outer copy's
     * effect comparisons off; two lambdas of one template keep apart. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_procedural_macro_lambda_settled_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_template_lambdas_apart_ok", NULL, 0));
    /* The probe scan finds a generated task as a parameter default, a task
     * value before a local of its name, a user expression macro's value
     * and every import form (each would otherwise be refused as "read
     * before they settled"). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_param_default_generated_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_param_default_shadowed_name_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_defer_wait_case("fx_local_shadow_later_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_user_expression_macro_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_defer_wait_case("fx_import_forms_ok", NULL, 0));
    /* A builtin never runs a function value it is handed. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_defer_wait_case("fx_builtin_never_invokes_ok", NULL, 0));
    assert_check_is_idempotent("typecheck", "fx_pure_ok");
}

/* The standard library holds no function value whose effects need a
 * settling copy: the probe scan skips its modules (typecheck_effects.c), and a
 * program that imports one, with no function value of its own, must still
 * settle in the real check. A stdlib lambda or task value with an effect
 * would surface here as the real check's "read before they settled". */
static void
test_tc_function_effects_stdlib_needs_no_copy(void)
{
    char src[256];
    char tag[96];
    for (size_t i = 0; velo_lang_stdlib_name(i) != NULL; i++) {
        const char *name = velo_lang_stdlib_name(i);
        if (name[0] == '_') {
            continue; /* internal: only its standard importer reaches it */
        }
        (void)snprintf(src, sizeof src,
                       "\"\"\"m\"\"\"\nimport %s\n\ntask main() -> int:\n"
                       "    \"\"\"d\"\"\"\n    return 0\n",
                       name);
        (void)snprintf(tag, sizeof tag, "fx_stdlib_%s", name);
        velo_lang_loaded_t loaded = {0};
        velo_lang_eval_diag_t diag = {0};
        /* Every module loads and checks, so none is skipped silently --
         * except `sort`, whose generic tasks no plain import instantiates
         * (refused as never called at a concrete type). */
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_case_load_src(src, tag, &loaded, &diag), name);
        velo_lang_typeinfo_t *types = NULL;
        velo_error_code_t rc =
            velo_lang_typecheck_types(loaded.merged, &diag, &types);
        TEST_ASSERT_NULL_MESSAGE(strstr(diag.msg, "settled"), diag.msg);
        if (strcmp(name, "sort") != 0) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
        }
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }
}

/* A task an item macro generates in ANOTHER user module, taken as a value
 * through `import X` and `import X as Y`: the dotted name must take the
 * synthesis-only copy, else the real check refuses it as "read before they
 * settled". The sibling module is written beside the loaded case. */
static void
test_tc_function_effects_generated_dotted_value(void)
{
    static const char *const mod_path = "fx_tc_genmod.velo";
    static const char mod_src[] = "\"\"\"m\"\"\"\n"
                                  "from tensoropt import tensor_opt\n"
                                  "import time\n"
                                  "@tensor_opt\n"
                                  "task slow(x: int) -> int:\n"
                                  "    \"\"\"d\"\"\"\n"
                                  "    time.sleep(1)\n"
                                  "    return x + 1\n";
    static const struct {
        const char *import;
        const char *qual;
    } rows[] = {{"import fx_tc_genmod", "fx_tc_genmod"},
                {"import fx_tc_genmod as Q", "Q"}};
    FILE *fp = fopen(mod_path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    size_t len = strlen(mod_src);
    size_t nw = fwrite(mod_src, 1, len, fp);
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));
    TEST_ASSERT_EQUAL_size_t(len, nw);
    char src[384];
    char tag[64];
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        (void)snprintf(src, sizeof src,
                       "\"\"\"m\"\"\"\n%s\n\ntask main() -> int:\n"
                       "    \"\"\"d\"\"\"\n"
                       "    g: (int) parks -> int = %s.slow_opt\n"
                       "    return g(1)\n",
                       rows[i].import, rows[i].qual);
        (void)snprintf(tag, sizeof tag, "fx_tc_genmod_main_%zu", i);
        velo_lang_loaded_t loaded = {0};
        velo_lang_eval_diag_t diag = {0};
        velo_error_code_t rc = velo_case_load_src(src, tag, &loaded, &diag);
        velo_lang_typeinfo_t *types = NULL;
        if (rc == VELO_SUCCESS) {
            rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
        }
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        if (rc != VELO_SUCCESS) {
            (void)remove(mod_path);
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    }
    (void)remove(mod_path);
}

/* A `parallel for` body may not reach a captured `mutates` function value
 * (a call, or a use that hands it on) nor pass an outer binding to a `mut`
 * parameter: the iterations run at once (gitea #1224). */
static void
test_tc_function_effects_parallel_for(void)
{
    static const char *const fv =
        "in a parallel for you cannot use '%s', declared outside the loop: it "
        "can hold a function that mutates, and the iterations run "
        "concurrently";
    static const char *const mut_a =
        "in a parallel for you can only mutate what you create inside the "
        "loop; 'a' is declared outside it";
    static const struct {
        const char *name;
        const char *var; /* NULL: the mutation rule's message */
        int line;
    } rows[] = {
        {"fx_pfor_call_captured", "h", 8},
        {"fx_pfor_call_inferred", "h", 7},
        {"fx_pfor_pass_captured", "h", 12},
        {"fx_pfor_struct_field", "hk", 11},
        {"fx_pfor_outer_mut_arg", NULL, 11},
        {"fx_pfor_lambda_mut_arg", NULL, 11},
        {"fx_pfor_protocol_mutates", "hs", 19},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char want[256];
        if (rows[i].var != NULL) {
            snprintf(want, sizeof want, fv, rows[i].var);
        } else {
            snprintf(want, sizeof want, "%s", mut_a);
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_defer_wait_case(rows[i].name, want, rows[i].line), rows[i].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_defer_wait_case("fx_pfor_pure_and_local_ok", NULL, 0));
    /* Numeric storage and a protocol no struct fills with a closure hold no
     * function. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_defer_wait_case("fx_pfor_tensor_struct_ok", NULL, 0));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_defer_wait_case("fx_pfor_pure_protocol_ok", NULL, 0));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_function_effects_spelled);
    RUN_TEST(test_tc_function_effects_written_twice);
    RUN_TEST(test_tc_function_effects_inferred);
    RUN_TEST(test_tc_function_effects_stdlib_needs_no_copy);
    RUN_TEST(test_tc_function_effects_generated_dotted_value);
    RUN_TEST(test_tc_function_effects_parallel_for);
    return UNITY_END();
}
