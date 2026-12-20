/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_macros.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h): the
 * @macro layer and query_as expansion checks.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/macros.velo (the purity routes in
 * macro_purity.velo), the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen.h" /* velo_lang_codegen_c: the emitter's belt */
#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h" /* the joint no user-facing message may carry */
#include "velo/lang/native.h" /* the pure and compile-time rows */
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h" /* the compile-time memory budget */

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

void
setUp(void)
{
}

/* The limit test_tc_macro_memory_budget lowers, put back even when one of
 * its asserts leaves it early. */
static int64_t g_saved_macro_memory = -1;

void
tearDown(void)
{
    if (g_saved_macro_memory >= 0) {
        velo_lang_macro_set_memory_limit(g_saved_macro_memory);
        g_saved_macro_memory = -1;
    }
}

/* gitea #727: a macro-spliced valued `return` in a generator body is refused at
 * compile time (template and procedural), a yielding / bare-return macro is
 * still accepted. */
void
test_typecheck_macro_valued_return_in_generator(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "macro_template_valued_return_in_generator",
                          "a generator returns its yields"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "macro_procedural_valued_return_in_generator",
                           "a generator returns its yields"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck",
                      "macro_template_bare_return_in_generator_ok"));
}

/* gitea #730: defer-in-defer, spliced by a macro, is refused by the checker
 * (template and procedural); a quoted defer outside a defer body is fine. */
void
test_typecheck_macro_defer_in_defer(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_types_msg("typecheck", "macro_template_defer_in_defer",
                          "'defer' inside a defer body is not supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_types_msg("typecheck",
                          "macro_template_multi_stmt_defer_in_defer",
                          "'defer' inside a defer body is not supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_UNEXPECTED,
        tc_case_loaded_msg("typecheck", "macro_procedural_defer_in_defer",
                           "'defer' inside a defer body is not supported"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "macro_template_defer_outside_defer_ok"));
}

/* gitea #744: the audit of parser-only rules against macro expansion. A
 * procedural macro's value is reified straight into the AST, bypassing the
 * lexer and the parser, so each rule the parser enforces on written source is
 * re-checked where the macro-built node lands: the literal's lexeme at reify,
 * the rest in the checker. Each refused shape has an accepted control. */
static void
assert_macro_refused(const char *name, velo_error_code_t code, const char *want)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        code, tc_case_loaded_msg("typecheck", name, want), name);
}

/* Literal text: reify re-lexes it (gitea #744). */
void
test_typecheck_macro_literal_lexemes(void)
{
    const char *lex = "text is not one source lexeme";
    const char *lits[] = {
        "macro_lit_str_unquoted",       "macro_lit_str_empty",
        "macro_lit_str_unterminated",   "macro_lit_char_two_cps",
        "macro_lit_char_unquoted",      "macro_lit_bytes_unquoted",
        "macro_lit_bytes_non_ascii",    "macro_lit_int_empty",
        "macro_lit_int_two_tokens",     "macro_lit_float_malformed",
        "macro_lit_float_double_minus", "macro_lit_float_bare_minus"};
    for (size_t i = 0; i < sizeof lits / sizeof lits[0]; i++) {
        assert_macro_refused(lits[i], VELO_ERROR_LANG_TYPE, lex);
    }
    /* gitea #497: the lexer's escape rule applies to a reified str / char. */
    assert_macro_refused("macro_lit_str_unknown_escape", VELO_ERROR_LANG_TYPE,
                         "unknown escape '\\q' in a str literal");
    assert_macro_refused("macro_lit_char_unknown_escape", VELO_ERROR_LANG_TYPE,
                         "unknown escape '\\q' in a char literal");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_lit_str_known_escapes_ok", ""));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_lit_well_formed_ok", ""));
    /* A hand-built `Ident(name, pos, True)` is honoured only on a builtin. */
    assert_macro_refused("macro_ident_builtin_on_user_name_refused",
                         VELO_ERROR_LANG_TYPE, "which is not a builtin name");
    assert_macro_refused("macro_ident_builtin_on_method_only_name_refused",
                         VELO_ERROR_LANG_TYPE, "which is not a builtin name");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck",
                           "macro_ident_builtin_on_builtin_name_ok", ""));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_lit_all_kinds_ok", ""));
    /* gitea #751: Float takes one leading '-' like Int. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_lit_float_negative_ok", ""));
}

/* gitea #2140: every name slot a macro can mint into is one identifier by
 * the lexer's rule, or reify refuses it, naming the slot (the C backend
 * writes these names into the emitted C, so C text in one was pasted into the
 * program). The checker is shared, so both backends refuse. */
void
test_typecheck_macro_minted_names(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"macro_name_let_injection_refused",
         "macro 'inj': a Let's name 'q = 0; /* INJ */ int64_t' is not one "
         "identifier"},
        {"macro_name_taskdecl_include_refused",
         "item macro 'mk': a TaskDecl's name 'evil(void);?#include <sy' is "
         "not one identifier"},
        {"macro_name_param_refused", "a Param's name 'a, int64_t b'"},
        {"macro_name_type_param_refused", "a type parameter's name 'T, U'"},
        {"macro_name_meta_refused", "a Meta's name 'pure x'"},
        {"macro_name_doc_two_lexemes_refused",
         "a string literal's text is not one source lexeme"},
        {"macro_name_ident_refused", "an Ident's name 'x) + (1'"},
        {"macro_name_attr_refused", "an Attr's name 'x; y'"},
        {"macro_name_kwarg_refused", "a KwArg's name 'a=1, b'"},
        {"macro_name_for_refused", "a For's name 'i; i < 9; i'"},
        {"macro_name_for_label_refused", "a For label's name 'outer: x'"},
        {"macro_name_while_label_refused", "a While label's name 'w;'"},
        {"macro_name_break_label_refused",
         "a Break/Continue label's name 'outer; goto x'"},
        {"macro_name_pattern_refused", "a Pattern's name 'y; z'"},
        {"macro_name_with_refused", "a With's name 'd) {'"},
        {"macro_name_type_refused", "a Type's name 'int64_t q; int'"},
        {"macro_name_keyword_refused", "a Let's name 'while'"},
        {"macro_name_runtime_prefix_refused",
         "a Let's name 'velo__t' is not one identifier (the prefix velo__ is "
         "the runtime's own namespace)"},
        {"macro_name_dotted_refused", "a Let's name 'a.b'"},
        {"macro_name_space_refused", "a Let's name ' q'"},
        {"macro_name_task_joint_refused",
         "a TaskDecl's name 'foo___M___bar' is not one identifier (___ is "
         "the compiler's own joint)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        assert_macro_refused(rows[i].name, VELO_ERROR_LANG_TYPE, rows[i].want);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_names_echo_ok", ""));
}

/* The C backend's belt behind reify: a local whose name is C text (renamed
 * here after the load, as reify would have minted it) fails the unit, and
 * none of that text reaches the emitted C. */
void
test_codegen_refuses_a_name_that_is_c_text(void)
{
    static const char inj[] = "q = 0; int injected_by_name";
    char *src = velo_case("typecheck", "macro_name_emitter_belt");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load_src(src, "macro_name_emitter_belt", &loaded, &diag),
        diag.msg);
    free(src);
    velo_ast_node_t *let = NULL;
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 4 &&
            memcmp(d->text, "main", 4) == 0) {
            let = d->b->items.items[0];
        }
    }
    TEST_ASSERT_NOT_NULL(let);
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, let->kind);
    let->text = inj;
    let->text_len = (uint32_t)(sizeof inj - 1);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lang_eval_diag_t cdiag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              velo_lang_codegen_c(loaded.merged, out, &cdiag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(cdiag.msg, "not a C identifier reached the C backend"),
        cdiag.msg);
    /* The sweep fails the unit before any C is written, so the first 4095
     * bytes are all there is; a unit that wrote more would need a loop. */
    char buf[4096];
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    errno = 0;
    size_t got = fread(buf, 1, sizeof buf - 1, out);
    TEST_ASSERT_EQUAL_INT(0, errno);
    buf[got] = '\0';
    fclose(out);
    TEST_ASSERT_NULL(strstr(buf, "injected_by_name"));
    velo_lang_loaded_free(&loaded);
}

/* `Match(subject, [])` is refused by the checker's MATCH arm. */
void
test_typecheck_macro_empty_match(void)
{
    assert_macro_refused("macro_procedural_empty_match",
                         VELO_ERROR_LANG_UNEXPECTED,
                         "a match needs at least one case");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_procedural_one_arm_match_ok",
                           ""));
}

/* A reflected generator body reused by an item macro: the YIELD arm refuses
 * it outside a generator and inside a defer body. */
void
test_typecheck_macro_yield_context(void)
{
    assert_macro_refused("macro_item_type_param_empty", VELO_ERROR_LANG_TYPE,
                         "type parameter 2 is empty");
    assert_macro_refused("macro_item_yield_outside_generator",
                         VELO_ERROR_LANG_UNEXPECTED,
                         "'yield' is only valid inside a generator task");
    assert_macro_refused("macro_item_yield_in_defer",
                         VELO_ERROR_LANG_UNEXPECTED,
                         "'yield' inside a defer body is not supported");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_msg("typecheck", "macro_item_generator_sibling_ok", ""));
}

/* MM v4 T0: a helper that pops a list aliased from a reflected argument, in
 * a pass that rewinds. A foreign argument made the pop copy the list into
 * the pass's scratch under the outer binding: a reify failure or a crash. */
static void
test_typecheck_macro_helper_pops_reflected_body(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded_msg(
                          "typecheck", "macro_helper_pops_reflected_body", ""));
}

/* A reified generator declaration keeps the parser's shape: a body, and the
 * `List[T]` annotation `-> yields T` is rewritten to. */
void
test_typecheck_macro_generator_shape(void)
{
    assert_macro_refused("macro_item_generator_bodyless",
                         VELO_ERROR_LANG_UNEXPECTED,
                         "a generator needs a body");
    assert_macro_refused("macro_item_generator_not_list",
                         VELO_ERROR_LANG_UNEXPECTED,
                         "a generator needs `-> yields T`");
}

/* The task item-macro (gitea #50 TM-S3) idempotence pin needs the REAL
 * multi-file LOADER, unlike assert_check_is_idempotent above: a case that
 * imports the `ast` module (`from ast import *`) resolves `TaskDecl`/
 * `List[TaskDecl]`/etc. only once the loader has MERGED that module's
 * declarations into the program — a bare velo_lexer_run + velo_parse (what
 * assert_check_is_idempotent does) never performs that merge, so every
 * `ast`-typed annotation would fail to resolve identically on every
 * iteration, satisfying the CONSISTENCY check for the wrong reason (three
 * identical FAILURES look the same as three identical successes to a
 * same-code-same-message comparison) and proving nothing about the actual
 * feature. velo_case_load (test_velo_load.h) goes through @ref
 * velo_lang_load_file — the same loader `velo prog.velo` itself uses, and
 * the one every OTHER item-macro codegen case in this file already loads
 * through — so `loaded.merged` here starts already merged, exactly the
 * shape the real VM-oracle-then-codegen path re-checks.
 *
 * Verifies MORE than assert_check_is_idempotent's own consistency check:
 * each of the 3 checks must actually SUCCEED (not merely agree on some
 * error), and the injected sibling named @p sibling_name must appear
 * EXACTLY ONCE in `loaded.merged->items` after all 3 — the direct assertion
 * against a double-injection a mere "same rc, same msg" comparison could
 * not see if grad_find_decl_named's own collision check (which turns a
 * double-injection into an error, not a silent duplicate — see
 * synthesize_item_macros_one_task's own comment) were ever bypassed by a
 * change elsewhere. */
static void
assert_item_macro_task_injection_is_idempotent(const char *group,
                                               const char *name,
                                               const char *sibling_name)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load(group, name, &loaded, &diag), diag.msg);
    for (int i = 0; i < 3; i++) {
        velo_lang_typeinfo_t *types = NULL;
        velo_lang_eval_diag_t d2 = {0};
        velo_error_code_t rc =
            velo_lang_typecheck_types(loaded.merged, &d2, &types);
        velo_lang_typeinfo_free(types);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, d2.msg);
    }
    size_t nfound = 0;
    size_t slen = strlen(sibling_name);
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == slen &&
            memcmp(d->text, sibling_name, slen) == 0) {
            nfound++;
        }
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, (int)nfound, sibling_name);
    velo_lang_loaded_free(&loaded);
}

/* Macro system S2 hygiene teeth (docs/macros-design.md DEC-MACRO-5): a
 * `@macro` template's FREE reference must never silently resolve to a
 * call-site local of the same name — the expander detects the would-be
 * capture and refuses with a named error. Neutering the detection (or the
 * hygienic rename it complements) turns this from a clean compile error into
 * the two `tmp`s silently colliding — proven by hand during S2's
 * implementation (planted in a scratch copy: with BOTH the rename AND this
 * detection disabled, the program compiles and RUNS, printing the caller's
 * `tmp` clobbered to the macro's internal value instead of its own). */
static void
test_tc_macro_would_be_capture_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_macro_would_be_capture",
                          "shadowed by a local of the same name"));
}

/* gitea #2053: the Domain's name is renamed with a template local of the same
 * name, so the expansion is refused as the inline program is. */
static void
test_tc_macro_domain_cancel_ambiguous_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "error_macro_domain_cancel_ambiguous",
                          "names both an open Domain and a local"));
}

/* gitea #918: an effectful argument read twice where no local can hold it. */
static void
test_tc_macro_repeated_effect_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_macro_repeated_effect_expression",
                          "parameter 'x' more than once"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_macro_repeated_effect_assigned",
                          "parameter 'a' more than once"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_macro_repeated_effect_captured",
                          "reads a name the template binds"));
}

/* gitea #918: the rows the ruling admits, and the ones it must not. */
static void
test_tc_macro_pure_builtin_rows(void)
{
    static const char *const pure[] = {
        "len", "str",  "abs",    "min", "max",   "round", "ord",
        "chr", "char", "format", "int", "float", "sum"};
    static const char *const impure[] = {"print", "stdin",  "open", "close",
                                         "read",  "recv",   "send", "append",
                                         "add",   "remove", "id",   "hash"};
    const char *dunder = NULL;
    for (size_t i = 0; i < sizeof pure / sizeof pure[0]; i++) {
        int at = velo_lang_native_find(pure[i], strlen(pure[i]));
        TEST_ASSERT_TRUE_MESSAGE(at >= 0, pure[i]);
        TEST_ASSERT_EQUAL_INT(VELO_NAT_PARK_NONE,
                              velo_lang_native_at(at)->park);
        TEST_ASSERT_TRUE_MESSAGE(
            velo_lang_native_is_pure(pure[i], strlen(pure[i]), &dunder),
            pure[i]);
    }
    for (size_t i = 0; i < sizeof impure / sizeof impure[0]; i++) {
        TEST_ASSERT_FALSE_MESSAGE(
            velo_lang_native_is_pure(impure[i], strlen(impure[i]), &dunder),
            impure[i]);
    }
    TEST_ASSERT_TRUE(velo_lang_native_is_pure("len", 3, &dunder));
    TEST_ASSERT_EQUAL_STRING("__len__", dunder);
    TEST_ASSERT_TRUE(velo_lang_native_is_pure("str", 3, &dunder));
    TEST_ASSERT_EQUAL_STRING("__str__", dunder);
    /* Every pure row, counted: a new row is a ruling, not a drive-by. */
    int rows = 0;
    for (int i = 0; velo_lang_native_at(i) != NULL; i++) {
        rows += velo_lang_native_at(i)->pure ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_INT((int)(sizeof pure / sizeof pure[0]), rows);
}

static void
test_tc_macro_pure_builtin_accepted(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "macro_repeated_pure_builtin_accepted"));
}

static void
test_tc_macro_impure_args_rejected(void)
{
    static const char *const cases[] = {
        "error_macro_repeated_impure_builtin",
        "error_macro_repeated_shadowed_builtin",
        "error_macro_repeated_shadowed_builtin_local",
        "error_macro_repeated_dunder_builtin",
        "error_macro_repeated_enum_dunder_builtin",
        "error_macro_repeated_shadowed_builtin_struct",
        "error_macro_repeated_pure_over_user_call",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", cases[i],
                              "parameter 'x' more than once"),
            cases[i]);
    }
}

/* Review Blocker, fixed: a self-recursive EXPRESSION macro must hit the
 * DEC-MACRO-7 DEPTH bound (a clean error) rather than exhaust the C stack (a
 * SIGSEGV with no diagnostic — measured before VELO_LANG_MACRO_MAX_DEPTH
 * existed, on a default stack; the far larger expansion-COUNT bound alone is
 * reached only after the stack is long gone). */
static void
test_tc_macro_self_recursive_expr_bounded(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_macro_self_recursive_expr_bounded",
                          "nested too deeply"));
}

/* Macro system S3 purity (docs/macros-design.md DEC-MACRO-7 point 3): a
 * PROCEDURAL macro's own body calling a `@native` task (math.sqrt) must be
 * refused BY NAME, before the sub-program is ever compiled or run — the
 * static call-graph walk (macro_check_purity), not a runtime crash or a
 * silent wrong answer. */
static void
test_tc_macro_purity_extern_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_purity_extern_rejected",
                           "which is an @extern/@native/coroutine-extern "
                           "task"));
}

/* The purity walk resolves a callee in its module's scope: a body-less task
 * reached through a module qualifier, an aliased qualifier, an aliased name
 * or a bodied helper is refused like the plain name. */
void
test_tc_macro_purity_extern_scoped_rejected(void)
{
    static const char *const cases[] = {
        "error_macro_purity_extern_qualified_rejected",
        "error_macro_purity_extern_module_alias_rejected",
        "error_macro_purity_extern_import_as_rejected",
        "error_macro_purity_extern_transitive_qualified_rejected",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", cases[i],
                               "which is an @extern/@native/coroutine-extern "
                               "task"),
            cases[i]);
    }
}

/* An enum sharing its module's name with a struct has no default text: a
 * named error, not a call of a task that was not minted. */
void
test_typecheck_enum_shares_name_with_struct_text(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "enum_shares_name_with_struct_text",
                           "enum 'X' has no text here"));
}

/* Macro system S3 purity: a PROCEDURAL macro's own body trying to `sleep`
 * must be refused BY NAME too — the syntactic park-kind check
 * (macro_kind_is_parking), not just the sub-VM's `no_park` runtime
 * backstop. */
static void
test_tc_macro_purity_sleep_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_purity_sleep_rejected",
                           "may not suspend"));
}

/* Macro system S3 fuel (docs/macros-design.md DEC-MACRO-7 point 1): a
 * PROCEDURAL macro's own body that never terminates must fail with a clean,
 * named, deterministic diagnostic once its VM-instruction budget
 * (VELO_CONFIG_MACRO_FUEL) is exhausted — never hang the compiler. */
static void
test_tc_macro_fuel_exhausted(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_fuel_exhausted",
                           "exceeded its compile-time step budget"));
}

/* gitea #2142: a macro's compile-time run holds at most its memory budget,
 * whatever grows (macro_memory.velo), with the budget at 2 MiB so a missed
 * route costs this test megabytes, not the box. Each refusal is the clean
 * compile error naming the budget; the two `_ok` cases fit in it. */
static void
test_tc_macro_memory_budget(void)
{
    g_saved_macro_memory = velo_lang_macro_memory_limit();
    velo_lang_macro_set_memory_limit((int64_t)2 << 20);
    static const char *const refused[] = {
        "error_macro_memory_str_doubling", "error_macro_memory_list_doubling",
        "error_macro_memory_str_repeat",   "error_macro_memory_dict_growth",
        "error_macro_memory_array",        "error_macro_memory_dunder",
        "error_macro_memory_generator",    "error_macro_memory_join",
        "error_macro_memory_recursion",    "error_macro_memory_render",
        "error_macro_memory_fstring",
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", refused[i],
                               "macro 'm': compile-time evaluation exceeded "
                               "its 2 MB memory budget"),
            refused[i]);
    }
    /* The run fits; reifying its shared value does not. */
    static const char *const reified[] = {
        "error_macro_memory_reify_shared",
        "error_macro_memory_reify_list",
        "error_macro_memory_reify_type",
        "error_macro_memory_reify_pattern",
    };
    for (size_t i = 0; i < sizeof reified / sizeof reified[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", reified[i],
                               "macro 'm': its output passes what is left "
                               "of the macro memory budget"),
            reified[i]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_memory_reify_type_deep",
                           "its value nests deeper than 200"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_memory_template_clones",
                           "template macro expansion exceeded its 2 MB "
                           "memory budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "macro_memory_template_small_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_const_clone_memory",
                           "constant references exceeded the 2 MB memory "
                           "budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "const_clone_memory_small_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_default_check_memory",
                           "default arguments exceeded the 2 MB memory "
                           "budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_default_check_method_memory",
                           "default arguments exceeded the 2 MB memory "
                           "budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_default_check_field_memory",
                           "default arguments exceeded the 2 MB memory "
                           "budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_default_check_kwfield_memory",
                           "default arguments exceeded the 2 MB memory "
                           "budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_refine_copy_memory",
                           "refinement predicates spliced into case arms "
                           "exceeded the 2 MB memory budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_tail_default_copy_memory",
                           "default arguments copied into tail calls "
                           "exceeded the 2 MB memory budget"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "default_check_memory_small_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "macro_memory_churn_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "macro_memory_bounded_ok"));
}

/* Macro system S3 hygiene (DEC-MACRO-5), review-caught: a PROCEDURAL
 * macro's own constructed binder colliding with an identifier already used
 * in the invocation's own arguments must be refused BY NAME, not silently
 * renamed one side of (see the case's own doc comment in typecheck.velo for
 * why the naive rename is unsafe here, unlike S2's template tier). */
static void
test_tc_macro_binder_collides_with_argument(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_binder_collides_with_argument",
                           "collides with an identifier already used in "
                           "this invocation's own arguments"));
}

/* Macro system S3 purity's IO half (DEC-MACRO-7 point 3), review-caught:
 * `print` resolves to no declaration at all, so the decl-resolution purity
 * check cannot see it — a dedicated by-name IO check is needed. */
static void
test_tc_macro_purity_io_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_purity_io_rejected",
                                             "which performs IO"));
}

/* Macro system S3, review-caught: a procedural macro invoking ANOTHER
 * macro via `@name(...)` must be a clean named refusal (the composition is
 * not implemented), never the "unknown attribute" a stripped `@macro` tag
 * would otherwise produce. */
static void
test_tc_macro_invokes_macro_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_invokes_macro_rejected",
                           "one macro invoking another via '@' is not "
                           "supported yet"));
}

/* A macro's fuel scales with its literal (VELO_CONFIG_MACRO_FUEL_PER_BYTE):
 * html.parse over a ~18 KB literal costs well past the fixed base (~100
 * steps per byte) and must still check; the runaway guard is
 * test_tc_macro_fuel_exhausted. */
void
test_tc_macro_fuel_scales_with_literal(void)
{
    static const char head[] =
        "\"\"\"m\"\"\"\n"
        "from ast import *\n"
        "import html\n"
        "\n"
        "@macro\n"
        "task rows(s: Expr) -> Expr ! MacroError:\n"
        "    \"\"\"d\"\"\"\n"
        "    match s:\n"
        "        case Str(t, pos):\n"
        "            match html.parse(t[3:len(t) - 3]):\n"
        "                case html.HtmlError(msg, at):\n"
        "                    fail MacroError(msg)\n"
        "                case nodes:\n"
        "                    return Int(str(len(nodes)))\n"
        "        case _:\n"
        "            fail MacroError(\"need a literal\")\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    n: int = @rows(\"\"\"";
    static const char row[] = "<p>row <b>cell</b> and <i>more</i></p>";
    static const char tail[] = "\"\"\")\n    return n\n";
    enum { NROWS = 480 };
    size_t cap = sizeof head + NROWS * (sizeof row - 1) + sizeof tail;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t n = 0;
    memcpy(src, head, sizeof head - 1);
    n += sizeof head - 1;
    for (int i = 0; i < NROWS; i++) {
        memcpy(src + n, row, sizeof row - 1);
        n += sizeof row - 1;
    }
    memcpy(src + n, tail, sizeof tail);
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc =
        velo_case_load_src(src, "macro_fuel_scales", &loaded, NULL);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
}

/* Macro system S3 fuel, review-caught: a NESTED vm_state_t (here, a
 * struct's `__str__` dunder sub-VM pulled via an f-string) must share the
 * SAME fuel budget as the macro invocation that spun it up, not escape it
 * with a fresh -1. Pins the fix (g_velo_macro_fuel is thread-local, shared
 * across every dispatch loop on this thread), not just the base mechanism
 * error_macro_fuel_exhausted already covers. */
static void
test_tc_macro_fuel_exhausted_nested_str(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_fuel_exhausted_nested_str",
                           "exceeded its compile-time step budget"));
}

/* Macro system S3, independently review-caught: a macro's fuel budget
 * bounds WORK, not the DEPTH of the value it builds — reify_expr's C-stack
 * recursion (astvalue.c) must be bounded separately (VELO_ASTVALUE_
 * REIFY_MAX_DEPTH) or an in-fuel macro can SIGSEGV the compiler. This case
 * pins the clean refusal, not the crash. */
static void
test_tc_macro_reify_too_deep(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_reify_too_deep",
                           "its value nests deeper than 200"));
}

/* Macro codegen MC-S1 (DEC-MC-2): the curated `Fail` reifies to the
 * ordinary VELO_AST_FAIL and is checked by the EXISTING arm against the
 * enclosing task's error set — a `fail` built by a macro gets no
 * carve-out. */
static void
test_tc_macro_fail_not_in_error_set(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_fail_not_in_error_set",
                           "not in this task's error set"));
}

/* Macro codegen MC-S1 (DEC-MC-2): same reified `Fail`, from a task with no
 * error union at all — the existing "'fail' requires the enclosing task to
 * be declared fallible" diagnostic. */
static void
test_tc_macro_fail_from_infallible(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_fail_from_infallible",
                           "requires the enclosing task to be declared "
                           "fallible"));
}

/* Macro codegen MC-S1 (DEC-MC-3): the curated `Propagate` reifies to the
 * ordinary VELO_AST_TRYPROP and is checked by the EXISTING arm against the
 * enclosing task's error set — a caller whose set lacks `ValueError` gets
 * the existing propagate diagnostic. */
static void
test_tc_macro_propagate_set_missing(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_propagate_set_missing",
                           "does not include every error it can carry"));
}

/* Macro system S3 purity, independently review-caught: an @extern reached
 * BY VALUE (a callback, never directly called) must be refused too — the
 * original purity walk inspected only a CALL's callee. */
static void
test_tc_macro_purity_extern_by_value_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_purity_extern_by_value_rejected",
                           "BY VALUE"));
}

/* gitea #2138: no route takes a macro's compile-time run outside the
 * program (macro_purity.velo). A bodied task taken as a value is walked like
 * a call; a dunder an operator reaches is refused by the compile-time VM,
 * naming the operation; pure builtins still run. */
static void
test_tc_macro_purity_routes(void)
{
    static const char *const walked[] = {
        "error_macro_purity_fn_value_rejected",
        "error_macro_purity_fn_value_arg_rejected",
        "error_macro_purity_fn_value_lambda_rejected",
        "error_macro_purity_item_fn_value_rejected",
    };
    for (size_t i = 0; i < sizeof walked / sizeof walked[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", walked[i],
                               "calls '_make_dir', which is an "
                               "@extern/@native/coroutine-extern task"),
            walked[i]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_purity_fn_value_qualified_rejected",
                           "calls '_disk_free', which is an "
                           "@extern/@native/coroutine-extern task"));
    static const struct {
        const char *name;
        const char *want;
    } ran[] = {
        {"error_macro_purity_dunder_str_rejected",
         "'fs.make_dir' cannot run at compile time"},
        {"error_macro_purity_dunder_fstring_rejected",
         "'fs.make_dir' cannot run at compile time"},
        {"error_macro_purity_dunder_hash_rejected",
         "'fs.make_dir' cannot run at compile time"},
        {"error_macro_purity_dunder_print_rejected",
         "'print' cannot run at compile time"},
        {"error_macro_purity_dunder_open_rejected",
         "'open' cannot run at compile time"},
        {"error_macro_purity_exit_rejected",
         "'exit' cannot run at compile time"},
        {"error_macro_purity_id_rejected", "'id' cannot run at compile time"},
    };
    for (size_t i = 0; i < sizeof ran / sizeof ran[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", ran[i].name, ran[i].want),
            ran[i].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "macro_purity_pure_builtins_ok"));
    /* A derived traversal's identity row is not `id`: still allowed. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded("typecheck", "macro_purity_derive_iter_ok"));
}

/* gitea #2138's two diagnostics: an error in an argument a procedural macro
 * carried into its expansion names the caller's file (the case's own, so no
 * path), at the argument (line 10 col 46 of the extracted case); and
 * `@is_function` of a value says it takes a type. */
static void
test_tc_macro_issue_diags(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags("typecheck", "error_macro_hole_reported_in_caller",
                             &diags));
    TEST_ASSERT_TRUE(diags.count >= 1);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'+' cannot mix int and str"),
        diags.items[0].msg);
    TEST_ASSERT_NULL_MESSAGE(diags.items[0].path, diags.items[0].path);
    TEST_ASSERT_EQUAL_UINT32(10, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(46, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_meta_is_function_not_a_type",
                           "'@is_function' takes a type"));
}

/* The rows a compile-time run may call: those reaching nothing outside the
 * program and computing from their arguments alone. */
static void
test_native_compile_time_rows(void)
{
    static const struct {
        const char *module; /* NULL: a global builtin */
        const char *name;
        bool ok;
    } rows[] = {
        {NULL, "len", true},
        {NULL, "id", false},
        {NULL, "open", false},
        {NULL, "exit", false},
        {NULL, "stdin", false},
        {"math", "sqrt", true},
        {"fs", "make_dir", false},
        {"datetime", "monotonic_ns", false},
        {"secrets", "os_random", false},
        {"logging", "set_level", false},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        size_t len = strlen(rows[i].name);
        int at = rows[i].module != NULL
                     ? velo_lang_native_find_in_module(rows[i].module,
                                                       rows[i].name, len)
                     : velo_lang_native_find(rows[i].name, len);
        TEST_ASSERT_TRUE_MESSAGE(at >= 0, rows[i].name);
        TEST_ASSERT_EQUAL_MESSAGE(
            rows[i].ok,
            velo_lang_native_compile_time_ok(velo_lang_native_at(at)),
            rows[i].name);
    }
}

/* Macro system S4 (docs/macros-design.md DEC-MACRO-6), §7's own S4 pin: "a
 * user `@derive`-alike beside a hand-written method must error like
 * `@derive[str]` does" — checked via method_lookup before derive_inject
 * runs, the same guard every `@derive[*]` synthesis function uses. */
static void
test_tc_macro_item_duplicate_method_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_duplicate_method",
                           "it already declares 'greet'"));
}

/* Macro system S4: an item macro's sole parameter must be typed exactly
 * `StructDecl` from the `ast` module (macro_item_param_ok). */
static void
test_tc_macro_item_wrong_param_type_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_wrong_param_type",
                           "must take 'StructDecl' from the 'ast' module as "
                           "its first parameter"));
}

/* Macro system S4: a PROCEDURAL item macro's return type must be exactly
 * `List[TaskDecl]` (macro_ast_decllist_type_ok), never `Expr`/`Stmt` (those
 * are S3's own return types — a plausible mistake this must still catch).
 * `List[TaskDecl]` replaced the curated `DeclList` sum in gitea #69 JL-S4. */
static void
test_tc_macro_item_wrong_return_type_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_wrong_return_type",
                           "return type must be exactly 'List[TaskDecl]'"));
}

/* Task item macros (gitea #50 TM-S3, docs/tensor-macro-design.md DEC-TM-7):
 * an item macro decorating a TASK must take 'TaskDecl' as its first
 * parameter, not 'StructDecl' (macro_item_param_ok's decorated_kind
 * dispatch) — the task-decorating twin of
 * test_tc_macro_item_wrong_param_type_rejected above. */
static void
test_tc_macro_item_task_wrong_param_type_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_task_wrong_param_type",
                           "must take 'TaskDecl' from the 'ast' module as "
                           "its first parameter"));
}

/* DEC-TM-7: an item macro cannot decorate a GENERIC task — its own type
 * parameters have no way to reach the macro's pre-Pass-1 sub-VM. */
static void
test_tc_macro_item_task_generic_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_item_task_generic",
                                             "cannot decorate a generic task"));
}

/* `Param.keyword_only`'s REIFY half (gitea #50 TM-S7, docs/tensor-macro-
 * design.md DEC-TM-9): a Param minted with keyword_only=True must reify to
 * a REAL keyword-only parameter — proven by the consequence a positional
 * call to it is then refused (too many positional arguments), the same
 * technique test_codegen_macro_item_task_mutable_param_reify uses for
 * Param.mutable. */
static void
test_tc_macro_item_task_keyword_only_reify(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_task_keyword_only_reify",
                           "too many positional arguments"));
}

/* `Param.has_default`'s REIFY refusal (gitea #50 TM-S7, DEC-TM-9): a Param
 * minted with has_default=True carries no default VALUE to reify an
 * initializer from, so reify must refuse it with a SPECIFIC diagnostic
 * (astvalue.c's ctx->reify_err) rather than the generic "could not be
 * reified" catch-all or, worse, silently minting a parameter with no
 * default at all. */
static void
test_tc_macro_item_task_has_default_reify_refused(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_task_has_default_reify",
                           "has_default=True, but no default value is "
                           "captured"));
}

/* DEC-TM-7: a task-decorating procedural item macro's return type must
 * still be exactly 'List[TaskDecl]' (macro_item_return_type_ok, shared
 * with the struct tier) — the task-decorating twin of
 * test_tc_macro_item_wrong_return_type_rejected above. */
static void
test_tc_macro_item_task_wrong_return_type_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_task_wrong_return_type",
                           "return type must be exactly 'List[TaskDecl]'"));
}

/* DEC-TM-7: a TEMPLATE item macro cannot decorate a task — its single
 * quoted decl cannot express `List[TaskDecl]`'s "zero or more siblings"
 * contract; only a PROCEDURAL item macro may decorate a task. */
static void
test_tc_macro_item_task_template_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_task_template",
                           "is a template macro; only a procedural item "
                           "macro may decorate a task"));
}

/* DEC-TM-7's own idempotence claim ("no separate bookkeeping beyond the
 * outer `!program->flag` guard and this function's own meta removal") —
 * checked, not merely argued: the VM-oracle-then-codegen path really does
 * check one merged AST twice (velo_lang_run_vm and the C backend's own
 * recording check both re-check `loaded.merged` — see assert_item_macro_
 * task_injection_is_idempotent's own doc for why the loader, not a bare
 * parse, is required here). TEETH-CHECKED during development by skipping
 * ONLY item_macro_meta_remove's own call: the FIRST check still succeeds
 * (program->flag guards the whole synthesis band, so nothing re-injects),
 * but `foo`'s `@inject_double` meta survives into the SECOND check, where
 * `!program->flag` now skips the WHOLE item-macro band (including the very
 * removal that would otherwise strip it) — yet the leftover meta is still
 * validated on every check, unconditionally, by velo_lang_meta_check
 * (meta.c), independent of program->flag. The second check therefore fails
 * loudly with "unknown attribute '@inject_double'" where the first
 * succeeded, exactly the drift this assertion's per-iteration
 * `TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, ...)` exists to catch —
 * so the meta removal is load-bearing for real check-twice idempotence, not
 * merely a hygiene nicety, matching DEC-TM-7's own claim. */
static void
test_tc_macro_item_task_inject_double_is_idempotent(void)
{
    assert_item_macro_task_injection_is_idempotent(
        "codegen", "macro_item_task_inject_double", "foo_double");
}

/* Macro system S4: an item macro's decl-shaped quote (`quote->b` left NULL)
 * must be refused BY NAME in expression position — macro_shape_t's
 * `is_item` flag, checked before expand_macro_expr ever calls
 * macro_expand_dispatch. Review-planted (neutering the flag): this
 * particular misuse still errors even without it (the pre-existing
 * `!shape.is_expr` check catches it right after), just with the wrong
 * message ("produces statements", not "produces a declaration") — naming
 * the real misuse is what `is_item` buys here, see the STATEMENT twin below
 * for where it also prevents a misleading message. */
static void
test_tc_macro_item_wrong_position_expr_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_wrong_position_expr",
                           "produces a declaration, not a value"));
}

/* The STATEMENT-position twin of the case above: try_expand_macro_stmt must
 * refuse the same decl-shaped quote before its own splice path, which
 * assumes `quote->b` is always populated. Review-planted (neutering the
 * guard): unlike the expression case, nothing else here catches the misuse
 * first — the program does not crash, but reports a misleading "out of
 * memory" instead of naming what went wrong. */
static void
test_tc_macro_item_wrong_position_stmt_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_wrong_position_stmt",
                           "produces a declaration, not a statement"));
}

/* Macro system S4's original v1 invocation surface was a BARE decorator
 * (DEC-MACRO-6) — a bracket argument (`@add_greet[1, 2]`, the shape
 * `@derive[str]` trains users to reach for) had to be refused by name, not
 * silently discarded (review-caught: synthesize_item_macros never read
 * meta->items at all, so the arguments simply vanished and the macro ran as
 * if they were never written). Macro hardening MHF-S4 (DEC-MHF-4) lifted
 * that blanket refusal for PROCEDURAL item macros (bracket args now bind
 * trailing `Expr` parameters — positively pinned VM==native by codegen-
 * parity's `macro_item_bracket_arg`) but kept it for the TEMPLATE tier
 * `add_greet` still is here — its `@quote` cannot name a bracket argument
 * any more than it can name the decorated struct, so `@add_greet[1, 2]` is
 * still refused, now with a template-specific message. */
static void
test_tc_macro_item_bracket_args_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_bracket_args",
                           "template macro and takes no bracket arguments"));
}

/* Macro hardening MHF-S4 (DEC-MHF-4): a PROCEDURAL item macro's bracket
 * arguments must match its declared `Expr` parameter count exactly, the
 * same posture macro_call_args_ok already takes for an ordinary macro
 * call's arity. */
static void
test_tc_macro_item_bracket_arity_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_bracket_arity",
                           "too many positional arguments (expected 1)"));
}

/* gitea #145 (docs/macros-design.md DEC-MACRO-11): a keyword bracket
 * argument now BINDS the macro parameter of that name, so what remains
 * refused is the ordinary call's own refusal — a keyword naming no
 * parameter at all. */
static void
test_tc_macro_item_bracket_unknown_kwarg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_bracket_unknown_kwarg",
                           "unexpected keyword argument 'nope'"));
}

/* gitea #145 (DEC-MACRO-11): the bracket's argument order is the ordinary
 * call's — positionals first, then keywords. */
static void
test_tc_macro_item_bracket_positional_after_kwarg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "error_macro_item_bracket_positional_after_kwarg",
            "a positional argument cannot follow a keyword argument"));
}

/* gitea #145 (DEC-MACRO-11): one parameter, two values. */
static void
test_tc_macro_item_bracket_duplicate_kwarg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_bracket_duplicate_kwarg",
                           "multiple values for parameter 'prefix'"));
}

/* gitea #145 (DEC-MACRO-11): a bracket parameter with no DEFAULT is still
 * required — the property that makes macro_item_bracket_default's omitted
 * arm a statement about the default rather than about brackets in general.
 */
static void
test_tc_macro_item_bracket_missing_arg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_bracket_missing_arg",
                           "missing argument for parameter 'prefix'"));
}

/* gitea #145 (DEC-MACRO-11, review-caught): an item macro's FIRST parameter
 * is bound from the decorated declaration at every invocation, so a default
 * for it is permanently dead — and it is well-typed, so nothing else would
 * catch it. */
static void
test_tc_macro_item_param0_default_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_param0_default",
                           "so a default for it can never be used"));
}

/* gitea #145 (DEC-MACRO-11): a keyword-only bracket parameter (after a bare
 * `*`) can be reached only by name — the ordinary call's rule, unchanged. */
static void
test_tc_macro_item_bracket_kwonly_positional_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_item_bracket_kwonly_positional",
                           "too many positional arguments (expected 1)"));
}

/* gitea #145 (DEC-MACRO-11): a `**kwargs` parameter has no macro argument
 * form — refused by name at the invocation, never bound to nothing. */
static void
test_tc_macro_item_bracket_kwargs_param_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_bracket_kwargs_param",
                           "'**kwargs' parameter takes no macro argument"));
}

/* gitea #145 (DEC-MACRO-11): a TEMPLATE macro cannot be variadic — a
 * quotation fills each hole with one expression and has no splice-a-list
 * form. Refused at the INVOCATION, since the same signature is legal for
 * the procedural tier. */
static void
test_tc_macro_template_vararg_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_template_vararg",
                                             "cannot take a variadic"));
}

/* gitea #145 (DEC-MACRO-11): a macro-syntax default is reflected, not
 * evaluated, so an ORDINARY call that would fall back to one is refused by
 * name rather than binding a different value from the one a macro
 * invocation's omission binds. */
static void
test_tc_macro_syntax_default_ordinary_call_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_macro_syntax_default_ordinary_call",
                           "has a macro-syntax default"));
}

/* Macro hardening MHF-S4 (DEC-MHF-4): a function-type literal inside an
 * item macro's `[...]` bracket has no curated `Expr` form either, and is
 * refused by name the same way. */
static void
test_tc_macro_item_bracket_functype_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_bracket_functype",
                           "a function type is not a valid bracket "
                           "argument"));
}

/* Macro system S4, review-caught Blocker (the "serious" half — a scope
 * LEAK, not merely a false negative): before synthesize_item_macros set
 * tc->cur_mod per struct, an item-macro decorator resolved against whatever
 * module the band happened to inherit (module 0, main's) rather than the
 * DECORATED STRUCT's own — so a decorator could silently expand using an
 * import list its own author never wrote. `lib2` declares `@add_greet
 * struct Gadget` and imports NOTHING; `main` defines `add_greet` and
 * imports only `Gadget`. `add_greet` is visible from module 0 (main, where
 * it is declared) but NOT from `lib2`'s own scope — this must be REJECTED,
 * the same "unknown attribute" a genuinely undefined decorator gets,
 * because DEC-MACRO-8's rule is "the ordinary import scope" of wherever the
 * decorator is WRITTEN, never of whatever module happens to compile it. */
static void
test_tc_macro_item_cross_module_no_leak(void)
{
    static const char *const main_src =
        "\"\"\"main defines add_greet itself -- it must NOT leak into "
        "lib2's own decorator resolution.\"\"\"\n"
        "from ast import *\n"
        "from velo_xmodleak_lib2 import Gadget\n"
        "\n"
        "@macro\n"
        "task add_greet(sd: StructDecl) -> List[TaskDecl]:\n"
        "    \"\"\"main's own item macro.\"\"\"\n"
        "    return @quote:\n"
        "        def greet(self) -> str:\n"
        "            return \"hi\"\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Never reached if the leak is caught.\"\"\"\n"
        "    return 0\n";
    /* lib2's own file carries the decorator but imports nothing that could
     * resolve it — `add_greet` is declared only in main_src, above. */
    static const char *const lib2_decorated_src =
        "\"\"\"lib2 imports nothing related to add_greet at all.\"\"\"\n"
        "@add_greet\n"
        "struct Gadget:\n"
        "    \"\"\"Decorated with a name lib2 never declared or "
        "imported.\"\"\"\n"
        "    n: int\n";

    FILE *lib2 = fopen("velo_xmodleak_lib2.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib2);
    size_t ln = strlen(lib2_decorated_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib2_decorated_src, 1, ln, lib2));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib2));

    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc =
        velo_case_load_src(main_src, "tc_xmodleak", &loaded, NULL);
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_typecheck(loaded.merged, NULL);
    }
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_xmodleak_lib2.velo");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
}

/* A two-module PROCEDURAL macro fixture: `pmac_mod.velo` holds the macros,
 * the entry source is checked through the real loader. Returns the check's
 * code; @p msg receives its message. */
static const char *const kPmacMod =
    "\"\"\"mod\"\"\"\n"
    "from ast import *\n"
    "@macro\ntask who() -> Expr:\n    \"\"\"w\"\"\"\n"
    "    return Ident(\"__name__\")\n"
    "@macro\ntask call_secret() -> Expr:\n    \"\"\"c\"\"\"\n"
    "    return Call(Ident(\"secret\"), [])\n"
    "task within() -> str:\n    \"\"\"w\"\"\"\n"
    "    return @who()\n";

static velo_error_code_t
check_with_pmac_mod(const char *main_src, char *msg, size_t msg_len)
{
    FILE *mf = fopen("pmac_mod.velo", "wb");
    TEST_ASSERT_NOT_NULL(mf);
    size_t ln = strlen(kPmacMod);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(kPmacMod, 1, ln, mf));
    TEST_ASSERT_EQUAL_INT(0, fclose(mf));
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src(main_src, "tc_pmac_main", &loaded, &diag);
    if (rc == VELO_SUCCESS) {
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
        velo_lang_typeinfo_free(types);
    }
    snprintf(msg, msg_len, "%s", diag.msg);
    velo_lang_loaded_free(&loaded);
    (void)remove("pmac_mod.velo");
    return rc;
}

/* A procedural macro that builds `__name__` would fold to its CALLER's
 * module: refused when the two differ; expanded in its own module it is fine.
 */
void
test_typecheck_pmacro_foreign_module_name_refused(void)
{
    char msg[512];
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_with_pmac_mod("\"\"\"main\"\"\"\nfrom pmac_mod import who\n"
                            "task main():\n    \"\"\"m\"\"\"\n"
                            "    print(@who())\n",
                            msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(msg, "macro 'who' reads '__name__', which here would be the "
                    "calling module's name"),
        msg);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, check_with_pmac_mod("\"\"\"main\"\"\"\nimport pmac_mod\n"
                                          "task main():\n    \"\"\"m\"\"\"\n"
                                          "    print(pmac_mod.within())\n",
                                          msg, sizeof msg));
}

/* A procedural macro naming a declaration only the caller's module has: the
 * reference is not visible from the macro's own module. */
void
test_typecheck_pmacro_reference_not_visible_from_macro_module(void)
{
    char msg[512];
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_with_pmac_mod(
            "\"\"\"main\"\"\"\nfrom pmac_mod import call_secret\n"
            "task secret() -> int:\n    \"\"\"s\"\"\"\n    return 7\n"
            "task main():\n    \"\"\"m\"\"\"\n    print(@call_secret())\n",
            msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(msg, "macro 'call_secret' produced a reference to 'secret', "
                    "which is not visible from the macro's own module"),
        msg);
}

/* Tensor macro TM-S2 (docs/tensor-macro-design.md DEC-TM-5's own nuance): a
 * reflected-then-reified multi-argument bracket on a non-array base stays
 * refused, identically to the source form -- MultiIndex introduces no new
 * ambiguity. Verified against the SAME message the un-macroed source form
 * `x[8, 4]` gets, from `reject_multi_arg_bracket` (typecheck_types.c). */
static void
test_tc_macro_multiindex_reify_generic_bracket_refused(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg(
            "typecheck", "error_macro_multiindex_reify_generic_bracket_refused",
            "a subscript takes ONE index; a bracket with several arguments "
            "indexes a Tensor or instantiates a const-generic task"));
    /* The un-macroed twin, same message, proving no divergence. */
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    static const char *const src_form = "\"\"\"d\"\"\"\n"
                                        "task main() -> int:\n"
                                        "    \"\"\"d\"\"\"\n"
                                        "    mut x: int = 5\n"
                                        "    return x[8, 4]\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src_form, strlen(src_form), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_error_code_t rc = velo_lang_typecheck_types(prog, &diag, &types);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "a subscript takes ONE index; a bracket with "
                         "several arguments indexes a Tensor or "
                         "instantiates a const-generic task"),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Macro hardening MHF-S2 (docs/macro-hardening-design.md DEC-MHF-2): a
 * dotted `mod.Name` argument in a `StructDecl`-typed parameter slot must
 * refuse a PRIVATE (leading-`_`) struct in another module.
 * `module_member_struct` is deliberately NOT scope-filtered (its own doc:
 * "the dotted path IS the authorization"), so privacy is a check
 * macro_resolve_structdecl_arg makes explicitly for the dotted form -- the
 * same one the dotted struct-constructor call (`:9192`) and the dotted TYPE
 * annotation path (`:4582-4587`) already make for themselves. Needs a real
 * (non-stdlib) sibling file, so this is hand-rolled rather than a
 * single-file `.velo` @case, the same reason test_tc_macro_item_cross_
 * module_no_leak above is. */
static void
test_tc_macro_structdecl_private_rejected(void)
{
    static const char *const lib_src =
        "\"\"\"A private struct, never reachable cross-module.\"\"\"\n"
        "struct _Secret:\n"
        "    \"\"\"d\"\"\"\n"
        "    k: int\n";
    static const char *const main_src =
        "\"\"\"A dotted reference to a private struct in another "
        "module.\"\"\"\n"
        "from ast import *\n"
        "import velo_structdecl_private_lib\n"
        "\n"
        "@macro\n"
        "task field_names(row: StructDecl) -> Expr:\n"
        "    \"\"\"d\"\"\"\n"
        "    return Str(\"\\\"x\\\"\")\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    print(@field_names(velo_structdecl_private_lib._Secret))\n"
        "    return 0\n";

    FILE *lib = fopen("velo_structdecl_private_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src(main_src, "tc_structdecl_private", &loaded, &diag);
    (void)remove("velo_structdecl_private_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    rc = velo_lang_typecheck(loaded.merged, &diag);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "is private to module"),
                                 diag.msg);
}

/* Macro hardening MHF-S1 (docs/macro-hardening-design.md DEC-MHF-5): a
 * PROCEDURAL macro declared `-> Expr ! MacroError` that actually `fail`s
 * must become a NAMED compile error at the INVOCATION -- naming the
 * macro's own message text verbatim, at the call site's line, not the
 * generic "could not be reified into Expr" fallback DEC-MHF-5 replaces
 * (see also test_tc_macro_reify_too_deep's message, the fallback this
 * would otherwise fall through to for ANY unrecognised result value). */
static void
test_tc_macro_fail_message(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags("typecheck", "error_macro_fail_message", &diags));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "bad SQL: no such column"),
        diags.items[0].msg);
    /* Reported at the `@require_column(42)` INVOCATION -- line 21 of the
     * case's own extracted source (velo_case's block starts right after the
     * `# @case` marker line), never the macro's own `fail` line inside its
     * body (line 16). */
    TEST_ASSERT_EQUAL_UINT32(21, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #1133: a MacroError carrying a position reports there. The
 * expression case passes the offending argument's reflected `pos` (`42`,
 * line 18 col 13 of the extracted case, the invocation being line 17); the
 * item case a `SourcePos` it built (line 15 col 5, the struct being line
 * 11). */
static void
expect_macro_error_at(const char *name, const char *msg, uint32_t line,
                      uint32_t col)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_diags("typecheck", name, &diags));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[0].msg, msg),
                                 diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(line, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(col, diags.items[0].col);
    velo_lang_diag_list_destroy(&diags);
}

static void
test_tc_macro_fail_at_pos(void)
{
    expect_macro_error_at("error_macro_fail_at_pos",
                          "need a string, got an int", 18, 13);
}

/* Inside a template expansion a reflected `pos` is the outer call site, so
 * the error stays at the inner invocation in the template (line 19 col 23)
 * with its "in expansion of" note (line 23 col 12). */
static void
test_tc_macro_fail_at_pos_in_template(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags("typecheck", "error_macro_fail_at_pos_in_template",
                             &diags));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "need a string, got an int"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(19, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(23, diags.items[0].col);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[1].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[1].msg, "in expansion of '@outer'"),
        diags.items[1].msg);
    TEST_ASSERT_EQUAL_UINT32(23, diags.items[1].line);
    TEST_ASSERT_EQUAL_UINT32(12, diags.items[1].col);
    velo_lang_diag_list_destroy(&diags);
}

static void
test_tc_macro_item_fail_at_pos(void)
{
    expect_macro_error_at("error_macro_item_fail_at_pos", "refused here", 15,
                          5);
}

/* DEC-MHF-5: a macro's fallible signature may name only 'MacroError' as its
 * error type -- `! SqlParseError` (a real, unrelated stdlib error struct)
 * is refused BY NAME at the signature, before the body is ever run. */
static void
test_tc_macro_fail_wrong_error_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_fail_wrong_error",
                           "may fail only with 'MacroError'"));
}

/* DEC-MHF-5's ITEM-macro twin: a PROCEDURAL item macro declared
 * `-> List[TaskDecl] ! MacroError` that `fail`s must become a compile error
 * naming the macro's own message, exactly like the expression/statement
 * tier. */
static void
test_tc_macro_item_fail_message(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_item_fail_message",
                           "struct must declare at least one field"));
}

/* DEC-MHF-5 point 4: a `fail MacroError(...)` message longer than
 * VELO_ASTVALUE_MACRO_ERROR_MSG_MAX is cut with a trailing "..." -- a
 * VISIBLE truncation. Teeth for the truncation itself: the tail the case
 * builds ("-TAIL") must NOT survive into the reported message, and "HEAD-"
 * (the untruncated head) must. */
static void
test_tc_macro_fail_message_truncated(void)
{
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_case_load("typecheck",
                                         "error_macro_fail_message_truncated",
                                         &loaded, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "HEAD-"), diag.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "..."), diag.msg);
    TEST_ASSERT_NULL_MESSAGE(strstr(diag.msg, "-TAIL"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* Macro hardening MHF-S2 (docs/macro-hardening-design.md DEC-MHF-2 step 2):
 * a `StructDecl`-slot argument shadowed by a LOCAL of the same name is
 * refused rather than silently resolved past the shadow -- DEC-MACRO-5's
 * would-be-capture posture applied to a type name. */
static void
test_tc_macro_structdecl_local_shadow_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_structdecl_local_shadow",
                           "is a local here"));
}

/* A `StructDecl`-slot argument naming nothing visible at all. */
static void
test_tc_macro_structdecl_unknown_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          tc_case_loaded_msg("typecheck",
                                             "error_macro_structdecl_unknown",
                                             "names no struct visible here"));
}

/* A `StructDecl`-slot argument resolving to a real declaration of the WRONG
 * kind (an enum) -- named by its actual kind, not a generic "not found". */
static void
test_tc_macro_structdecl_not_a_struct_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_structdecl_not_a_struct",
                           "is an enum, not a struct"));
}

/* A `StructDecl`-slot argument that is not a name at all (a call
 * expression) -- refused by name rather than mis-resolved. */
static void
test_tc_macro_structdecl_not_a_name_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_structdecl_not_a_name",
                           "must be the NAME of a struct"));
}

/* Review-caught (macro hardening MHF-S2): the DOTTED twin of
 * test_tc_macro_structdecl_local_shadow_rejected above -- a local shadowing
 * what would otherwise be a module qualifier (`p.x` where `p` is a `Point`
 * local) must fall through to the generic not-a-name refusal, never be
 * read as a dotted module access. */
static void
test_tc_macro_structdecl_dotted_shadow_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_macro_structdecl_dotted_shadow",
                           "must be the NAME of a struct"));
}

/* gitea #273, defect 1: a diagnostic raised on a node a macro's `@quote`
 * expanded must name the LOCAL as written ('n'), never the checker's own
 * hygienic rename ('n___X___<id>') -- the mangle joint must not survive
 * into the message at all. gitea #273, defect 2: the position is the
 * READ INSIDE THE TEMPLATE (line 12, `print(f"{n}")`), not the invocation
 * (line 17) -- plus a trailing NOTE naming the expansion, at the
 * invocation's own line/col. */
static void
test_tc_macro_expansion_unmangled_name(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags("typecheck",
                             "error_macro_expansion_unmangled_name", &diags));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'n' may be used before it is assigned"),
        diags.items[0].msg);
    /* The unforgeable joint (mangle.h) must be GONE from the message --
     * proof the fix is "unmangle", not "got lucky on this one name". */
    TEST_ASSERT_NULL_MESSAGE(
        strstr(diags.items[0].msg, VELO_MANGLE_JOINT_EXPANSION),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(12, diags.items[0].line);
    TEST_ASSERT_EQUAL_UINT32(15, diags.items[0].col);
    TEST_ASSERT_NULL(diags.items[0].path); /* the case's own (main) file */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[1].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[1].msg, "in expansion of '@bogus'"),
        diags.items[1].msg);
    TEST_ASSERT_EQUAL_UINT32(17, diags.items[1].line);
    TEST_ASSERT_EQUAL_UINT32(5, diags.items[1].col);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #273: a macro invoking another macro invoking another. One NOTE
 * per level, INNERMOST FIRST -- level_c's own invocation (inside level_b's
 * template) comes before level_b's (inside level_a's template), which
 * comes before level_a's (the line the programmer actually wrote, in
 * `main`). Bounded, and this is well under any bound. */
static void
test_tc_macro_expansion_nested_notes(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags("typecheck", "error_macro_expansion_nested_notes",
                             &diags));
    TEST_ASSERT_EQUAL_size_t(4, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_EQUAL_UINT32(11, diags.items[0].line);
    for (size_t i = 1; i < diags.count; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[i].severity);
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[1].msg, "in expansion of '@level_c'"),
        diags.items[1].msg);
    TEST_ASSERT_EQUAL_UINT32(18, diags.items[1].line);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[2].msg, "in expansion of '@level_b'"),
        diags.items[2].msg);
    TEST_ASSERT_EQUAL_UINT32(25, diags.items[2].line);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[3].msg, "in expansion of '@level_a'"),
        diags.items[3].msg);
    TEST_ASSERT_EQUAL_UINT32(30, diags.items[3].line);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #273: process_files_with_arguments lives in stdlib fileutils.velo;
 * process_file is defined in the CASE's own (main) file. The failing read
 * is in the main file (process_file's own template); the INNERMOST note
 * is fileutils.velo's own `@process_file(...)` call (a DIFFERENT file --
 * its `.path` must say so, matching the loader's synthetic stdlib path);
 * the OUTERMOST note is back in the main file, at the real invocation. */
static void
test_tc_macro_expansion_cross_module_path(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags(
            "typecheck", "error_macro_expansion_cross_module_path", &diags));
    TEST_ASSERT_EQUAL_size_t(3, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "'n' may be used before it is assigned"),
        diags.items[0].msg);
    TEST_ASSERT_NULL_MESSAGE(diags.items[0].path, diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(18, diags.items[0].line);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[1].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[1].msg, "in expansion of '@process_file'"),
        diags.items[1].msg);
    /* fileutils.velo, not the case's own file -- the loader's synthetic
     * stdlib path (module_path's own doc; see the loader's <name> form). */
    TEST_ASSERT_NOT_NULL(diags.items[1].path);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[1].path, "fileutils"),
                                 diags.items[1].path);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[2].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[2].msg,
               "in expansion of '@process_files_with_arguments'"),
        diags.items[2].msg);
    TEST_ASSERT_NULL_MESSAGE(diags.items[2].path, diags.items[2].path);
    TEST_ASSERT_EQUAL_UINT32(23, diags.items[2].line);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #273: the fix is not specific to #272's definite-assignment
 * message -- an ORDINARY type-mismatch inside a `@quote` body gets the
 * same in-body position and expansion note. */
static void
test_tc_macro_expansion_type_mismatch(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_diags("typecheck", "error_macro_expansion_type_mismatch",
                             &diags));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "cannot mix str and int"),
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(9, diags.items[0].line);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[1].msg, "in expansion of '@bogus'"),
        diags.items[1].msg);
    TEST_ASSERT_EQUAL_UINT32(14, diags.items[1].line);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #273: a NOTE is attached only alongside an ERROR (the final
 * diag_add_in site typecheck.c gates it behind). The same macro shape as
 * test_tc_macro_expansion_unmangled_name, but `n` is assigned on every
 * path: no error, so no stray expansion note either -- and nothing for
 * --notes-as-errors to promote on an otherwise-clean program. */
static void
test_tc_macro_expansion_note_absent_when_clean(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_loaded_diags("typecheck",
                             "macro_expansion_note_absent_when_clean", &diags));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

void
test_tc_query_as_selecti_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_query_as_selecti",
                                             "query_as: invalid SQL"));
}

/* Macro hardening MHF-S5 (gitea #39 dogfood closer): `@query_as`'s
 * field-match check (step 4) rejects a SELECTed column ('nmii') that
 * names no matching struct field ('nimi'), naming both in the macro's
 * OWN message -- the driving example's headline property. */
static void
test_tc_query_as_field_mismatch_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_query_as_field_mismatch",
                           "does not match struct 'Kayttaja' field 'nimi'"));
}

/* Macro hardening MHF-S5 (gitea #39 dogfood closer): `@query_as` v1's
 * fixed one-argument signature (no variadic parameter list exists for a
 * procedural macro) rejects SQL referencing a different parameter count. */
static void
test_tc_query_as_param_count_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_query_as_param_count",
                                             "SQL references 2 parameter(s)"));
}

/* Macro hardening MHF-S5 (review-caught): `_check_columns`'s COUNT half
 * (checked before the per-name walk) rejects a SELECT naming fewer
 * columns than the struct has fields -- distinct from the per-name
 * mismatch (test_tc_query_as_field_mismatch_rejected) and the $N-count
 * check (test_tc_query_as_param_count_rejected) above, neither of which
 * exercises this branch. */
static void
test_tc_query_as_column_count_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_query_as_column_count",
                           "SELECT names 1 column(s) but struct "
                           "'Kayttaja' has 2 field(s)"));
}

/* Macro codegen MC-S2 (docs/macro-codegen-design.md §4): the v1 column-type
 * table refuses a field type outside its scope (`bool`, here), naming the
 * field and its type in the macro's OWN message. */
static void
test_tc_query_as_unsupported_field_type_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_query_as_unsupported_field_type",
                           "unsupported field type 'bool' for field "
                           "'active'"));
}

/* Macro codegen MC-S2 (DEC-MC-5): `err` resolves through the SAME
 * macro_resolve_structdecl_arg `row` already uses -- an enum in `err`'s
 * position hits the existing "is an enum, not a struct" refusal, with no
 * query_as-specific check involved. */
static void
test_tc_query_as_err_not_struct_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_loaded_msg("typecheck",
                                             "error_query_as_err_not_struct",
                                             "is an enum, not a struct"));
}

/* Macro codegen MC-S2 (DEC-MC-5's own precondition): `err`'s first field
 * must be `str` (the message) -- `query_as`'s own `_check_err_struct`
 * check, naming the struct and the type it actually found. */
static void
test_tc_query_as_err_first_field_not_str_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_query_as_err_first_field_not_str",
                           "error struct 'BadErr' first field must be "
                           "'str' (the message), found 'int'"));
}

/* Macro codegen MC-S2: an `int` column's generated read Propagates an
 * `int(...)` conversion -- an ordinary postfix `!`, checked by the SAME
 * existing arm a hand-written one is. A caller declaring only `! DbError`
 * (missing `ValueError`) hits the ordinary "does not include every error
 * it can carry" diagnostic at the invocation -- `query_as` performs no
 * separate check for this. */
static void
test_tc_query_as_int_column_needs_valueerror(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "query_as_int_column_needs_valueerror",
                           "does not include every error it can carry"));
}

/* Macro codegen MC-S2 (DEC-MC-5's own precondition, independent-review
 * Should-fix #3): `err` must declare EXACTLY ONE field (the macro builds
 * a one-argument `err(<message>)` constructor call), not merely have a
 * `str` first field -- a second field (the stdlib's own `ValueError`
 * shape) is refused by name rather than surfacing as the compiler's own
 * arity error deep inside the reified body. */
static void
test_tc_query_as_err_too_many_fields_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "error_query_as_err_too_many_fields",
                           "must declare exactly one field ('str', the "
                           "message) -- found a second field 'code'"));
}

/* Macro codegen MC-S2 (independent-review Should-fix #2): the v1
 * column-type table's `T | None` row refuses a held type it does not
 * map (`bool`), distinct from a bare unsupported field type. */
static void
test_tc_query_as_nullable_unsupported_inner_rejected(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck",
                           "error_query_as_nullable_unsupported_inner",
                           "unsupported field type 'bool | None' for "
                           "field 'active'"));
}

/* A procedural macro cannot forge open()'s perm= rewrite: a pinned `open`
 * callee with a third positional is refused (gitea #1358). */
void
test_typecheck_pmacro_open_positional_perm_refused(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_loaded_msg("typecheck", "pmacro_open_positional_perm_refused",
                           "open()'s permission is the perm= keyword"));
}

/* A statement macro that assigns its place argument can rebind a loop
 * variable: the loop-variable rule runs again on the checked body, where the
 * macro is expanded (plain, destructured, Dict key, nested block, coop). */
void
test_tc_macro_rebinds_loop_var(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"macro_rebinds_loop_var_rejected",
         "cannot change the loop variable 'i' inside the loop"},
        {"macro_rebinds_unpacked_loop_var_rejected",
         "cannot change the loop variable 'b' inside the loop"},
        {"macro_rebinds_dict_key_rejected",
         "cannot change the loop variable 'k' inside the loop"},
        {"macro_rebinds_loop_var_nested_rejected",
         "cannot change the loop variable 'i' inside the loop"},
        {"macro_rebinds_coop_loop_var_rejected",
         "cannot change the loop variable 'i' inside the loop"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "macro_rebinds_other_name_in_loop_ok"));
}

/* A template's `parallel for` result name is one of its binders: renamed by
 * hygiene, so it neither leaks into the caller nor collides with a caller
 * local of the same name. */
void
test_tc_macro_pfor_result_name_hygiene(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        tc_case_types_msg("typecheck", "macro_pfor_result_name_leak_rejected",
                          "unbound name 'out'"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "macro_pfor_result_name_shadow_ok"));
}

/* A procedural macro's subprogram leaves out every checker-minted error
 * type (an ambient struct, an error union) and mints its own; cloning them
 * made a builtin name read as a user struct, a union name a missing struct,
 * or a union's variants the parent's. Loaded, since `@template` is stdlib. */
void
test_tc_macro_beside_minted_errors(void)
{
    static const char *const cases[] = {
        "macro_beside_ambient_error_method_ok",
        "macro_beside_ambient_error_union_ok",
        "macro_beside_user_error_union_method_ok",
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_loaded_t loaded = {0};
        velo_lang_eval_diag_t diag = {0};
        velo_error_code_t rc =
            velo_case_load("typecheck", cases[i], &loaded, &diag);
        if (rc == VELO_SUCCESS) {
            velo_lang_typeinfo_t *types = NULL;
            rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
            velo_lang_typeinfo_free(types);
        }
        velo_lang_loaded_free(&loaded);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_macro_would_be_capture_rejected);
    RUN_TEST(test_tc_macro_domain_cancel_ambiguous_rejected);
    RUN_TEST(test_tc_macro_repeated_effect_rejected);
    RUN_TEST(test_tc_macro_pure_builtin_rows);
    RUN_TEST(test_tc_macro_pure_builtin_accepted);
    RUN_TEST(test_tc_macro_impure_args_rejected);
    RUN_TEST(test_tc_macro_self_recursive_expr_bounded);
    RUN_TEST(test_tc_macro_purity_extern_rejected);
    RUN_TEST(test_tc_macro_purity_sleep_rejected);
    RUN_TEST(test_tc_macro_fuel_exhausted);
    RUN_TEST(test_tc_macro_memory_budget);
    RUN_TEST(test_tc_macro_fuel_scales_with_literal);
    RUN_TEST(test_tc_macro_binder_collides_with_argument);
    RUN_TEST(test_tc_macro_purity_io_rejected);
    RUN_TEST(test_tc_macro_invokes_macro_rejected);
    RUN_TEST(test_tc_macro_fuel_exhausted_nested_str);
    RUN_TEST(test_tc_macro_reify_too_deep);
    RUN_TEST(test_tc_macro_fail_not_in_error_set);
    RUN_TEST(test_tc_macro_fail_from_infallible);
    RUN_TEST(test_tc_macro_propagate_set_missing);
    RUN_TEST(test_tc_macro_purity_extern_by_value_rejected);
    RUN_TEST(test_tc_macro_purity_routes);
    RUN_TEST(test_native_compile_time_rows);
    RUN_TEST(test_tc_macro_issue_diags);
    RUN_TEST(test_tc_macro_item_duplicate_method_rejected);
    RUN_TEST(test_typecheck_macro_helper_pops_reflected_body);
    RUN_TEST(test_tc_macro_item_wrong_param_type_rejected);
    RUN_TEST(test_tc_macro_item_wrong_return_type_rejected);
    RUN_TEST(test_tc_macro_item_task_wrong_param_type_rejected);
    RUN_TEST(test_tc_macro_item_task_generic_rejected);
    RUN_TEST(test_tc_macro_item_task_keyword_only_reify);
    RUN_TEST(test_tc_macro_item_task_has_default_reify_refused);
    RUN_TEST(test_tc_macro_item_task_wrong_return_type_rejected);
    RUN_TEST(test_tc_macro_item_task_template_rejected);
    RUN_TEST(test_tc_macro_item_task_inject_double_is_idempotent);
    RUN_TEST(test_tc_macro_item_wrong_position_expr_rejected);
    RUN_TEST(test_tc_macro_item_wrong_position_stmt_rejected);
    RUN_TEST(test_tc_macro_item_bracket_args_rejected);
    RUN_TEST(test_tc_macro_item_bracket_arity_rejected);
    RUN_TEST(test_tc_macro_item_bracket_unknown_kwarg_rejected);
    RUN_TEST(test_tc_macro_item_bracket_positional_after_kwarg_rejected);
    RUN_TEST(test_tc_macro_item_bracket_duplicate_kwarg_rejected);
    RUN_TEST(test_tc_macro_item_bracket_missing_arg_rejected);
    RUN_TEST(test_tc_macro_item_param0_default_rejected);
    RUN_TEST(test_tc_macro_item_bracket_kwonly_positional_rejected);
    RUN_TEST(test_tc_macro_item_bracket_kwargs_param_rejected);
    RUN_TEST(test_tc_macro_template_vararg_rejected);
    RUN_TEST(test_tc_macro_syntax_default_ordinary_call_rejected);
    RUN_TEST(test_tc_macro_item_bracket_functype_rejected);
    RUN_TEST(test_tc_macro_item_cross_module_no_leak);
    RUN_TEST(test_tc_macro_fail_message);
    RUN_TEST(test_tc_macro_fail_at_pos);
    RUN_TEST(test_tc_macro_item_fail_at_pos);
    RUN_TEST(test_tc_macro_fail_at_pos_in_template);
    RUN_TEST(test_tc_macro_fail_wrong_error_rejected);
    RUN_TEST(test_tc_macro_item_fail_message);
    RUN_TEST(test_tc_macro_fail_message_truncated);
    RUN_TEST(test_tc_macro_structdecl_local_shadow_rejected);
    RUN_TEST(test_tc_macro_structdecl_unknown_rejected);
    RUN_TEST(test_tc_macro_structdecl_not_a_struct_rejected);
    RUN_TEST(test_tc_macro_structdecl_not_a_name_rejected);
    RUN_TEST(test_tc_macro_structdecl_dotted_shadow_rejected);
    RUN_TEST(test_tc_macro_expansion_unmangled_name);
    RUN_TEST(test_tc_macro_expansion_nested_notes);
    RUN_TEST(test_tc_macro_expansion_cross_module_path);
    RUN_TEST(test_tc_macro_expansion_type_mismatch);
    RUN_TEST(test_tc_macro_expansion_note_absent_when_clean);
    RUN_TEST(test_tc_macro_multiindex_reify_generic_bracket_refused);
    RUN_TEST(test_tc_query_as_selecti_rejected);
    RUN_TEST(test_tc_query_as_field_mismatch_rejected);
    RUN_TEST(test_tc_query_as_param_count_rejected);
    RUN_TEST(test_tc_query_as_column_count_rejected);
    RUN_TEST(test_tc_query_as_unsupported_field_type_rejected);
    RUN_TEST(test_tc_query_as_err_not_struct_rejected);
    RUN_TEST(test_tc_query_as_err_first_field_not_str_rejected);
    RUN_TEST(test_tc_query_as_int_column_needs_valueerror);
    RUN_TEST(test_tc_query_as_err_too_many_fields_rejected);
    RUN_TEST(test_tc_query_as_nullable_unsupported_inner_rejected);
    RUN_TEST(test_tc_macro_structdecl_private_rejected);
    RUN_TEST(test_typecheck_macro_valued_return_in_generator);
    RUN_TEST(test_tc_macro_purity_extern_scoped_rejected);
    RUN_TEST(test_typecheck_enum_shares_name_with_struct_text);
    RUN_TEST(test_typecheck_macro_defer_in_defer);
    RUN_TEST(test_typecheck_macro_literal_lexemes);
    RUN_TEST(test_typecheck_macro_minted_names);
    RUN_TEST(test_codegen_refuses_a_name_that_is_c_text);
    RUN_TEST(test_typecheck_macro_empty_match);
    RUN_TEST(test_typecheck_macro_yield_context);
    RUN_TEST(test_typecheck_macro_generator_shape);
    RUN_TEST(test_typecheck_pmacro_foreign_module_name_refused);
    RUN_TEST(test_typecheck_pmacro_reference_not_visible_from_macro_module);
    RUN_TEST(test_typecheck_pmacro_open_positional_perm_refused);
    RUN_TEST(test_tc_macro_rebinds_loop_var);
    RUN_TEST(test_tc_macro_pfor_result_name_hygiene);
    RUN_TEST(test_tc_macro_beside_minted_errors);
    return UNITY_END();
}
