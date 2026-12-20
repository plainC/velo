/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_meta.c
 * @brief Unit tests for the `@` meta layer (meta.h) — compile-time attributes.
 *
 * `@` marks compile-time evaluation, in two forms told apart by the bracket.
 *
 * A DECORATOR (`@name[args]`) parameterises the declaration below it:
 * `@deprecated` on a task makes every call to it a WARNING (not an error), and
 * the deprecation reaches the task's velo_task_info_t.
 *
 * An ACTION (`@name(args)`) decorates nothing and fires where it is written:
 * `@compile_error` / `@compile_warning` / `@compile_note` report their message
 * verbatim, at that line — the action pass running BEFORE the type check, so an
 * `@compile_error` is not buried under the errors of the stub it guards.
 *
 * A malformed attribute — an unknown name, bad arguments, the wrong bracket,
 * the wrong position — is an error. Both passes run inside the type check, so
 * every backend sees the same verdict.
 */

#include <stdint.h> /* uint32_t (a diagnostic's line, a prefix's length) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* VELO_CONFIG_PRIORITY_BANDS (the band census) */
#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/meta.h" /* the @priority band table, for the same */
#include "velo/lang/parser.h"
#include "velo/lang/stdlib.h" /* the `velo` module's source, for the same */
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h" /* velo_lang_cell_t (a run's result) */
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids (per-case id reset) */

#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load: a case that IMPORTS */
#include "unity.h"

void
setUp(void)
{
    /* Each case's `velo_lang_run_vm` stands up a scheduler and tears it down,
     * and ids are reclaimed on destroy — so this is no longer load-bearing for
     * exhaustion (it was, until velo_scheduler_destroy started giving the id
     * back). Kept for the reason the engine-driving integration tests keep it:
     * every case starts from a known id space, so a case cannot be perturbed by
     * whatever ran before it. */
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* Lex + parse + check a case, collecting its diagnostics. A LEX/PARSE failure
 * is reported through the return code too (the attribute-placement rule is a
 * parse error), so `diags` is only meaningful on a successful parse. */
static velo_error_code_t
check_case(const char *name, velo_lang_diag_list_t *diags,
           const velo_lang_diag_policy_t *policy)
{
    char *src = velo_case("meta", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &toks);
    if (rc == VELO_SUCCESS) {
        rc = velo_parse(&toks, &prog, NULL);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_typecheck_diags(prog, NULL, diags, policy, NULL);
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* @ref check_case for a case that IMPORTS (`from autograd import autograd`):
 * load it (and every module it imports) through the REAL loader, exactly as
 * `assert_codegen_loaded_pure` does for the codegen group — a raw lex+parse
 * never resolves an import at all (confirmed the hard way, this slice: a
 * first draft used bare `check_case` here and every `autograd_*` case failed
 * with "unknown attribute '@autograd'", because `autograd`'s declarations
 * were never merged in). */
static velo_error_code_t
check_case_loaded(const char *name, velo_lang_diag_list_t *diags,
                  const velo_lang_diag_policy_t *policy)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_case_load("meta", name, &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    rc = velo_lang_typecheck_diags(loaded.merged, NULL, diags, policy, NULL);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* Lex + parse + RUN a case on the VM. The expansions' whole claim is about the
 * program that comes out the other side — which arm a `@if` selected, what a
 * `@typename` folded to — and that is a fact about the RUNNING program, not
 * about the checker's verdict. */
static velo_error_code_t
run_case(const char *name, velo_lang_cell_t *out)
{
    char *src = velo_case("meta", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &toks);
    if (rc == VELO_SUCCESS) {
        rc = velo_parse(&toks, &prog, NULL);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_run_vm(prog, "main", out, NULL, NULL);
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* run_case through the loader, so the prelude is in scope: a struct's `==`
 * with `__eq__` is a call of the prelude's `_eq_dispatch` (gitea #1436). */
static velo_error_code_t
run_case_loaded(const char *name, velo_lang_cell_t *out)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_case_load("meta", name, &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    rc = velo_lang_run_vm(loaded.merged, "main", out, NULL, NULL);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* The only diagnostic of severity @p sev in @p diags (fails if there isn't
 * exactly one). */
static const velo_lang_diag_t *
only_diag(const velo_lang_diag_list_t *diags, velo_lang_severity_t sev)
{
    const velo_lang_diag_t *found = NULL;
    for (size_t i = 0; i < diags->count; i++) {
        if (diags->items[i].severity == sev) {
            TEST_ASSERT_NULL_MESSAGE(found, "more than one diagnostic");
            found = &diags->items[i];
        }
    }
    TEST_ASSERT_NOT_NULL(found);
    return found;
}

/* Calling a @deprecated task warns — and the program still compiles. */
void
test_meta_deprecated_call_warns(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_call", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    /* The attribute's message is carried into the diagnostic; the position is
     * the CALL, not the declaration. */
    TEST_ASSERT_EQUAL_STRING("task 'send' is deprecated: use send_v2 instead",
                             w->msg);
    TEST_ASSERT_EQUAL_UINT32(13, w->line); /* `return send(1) + …` in main */
    velo_lang_diag_list_destroy(&diags);
}

/* A bare `@deprecated` (no message) still deprecates. */
void
test_meta_deprecated_bare(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_bare", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("task 'send' is deprecated", w->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* The warning is raised at the USE, not the declaration: a deprecated task that
 * is never called is not a diagnostic at all. */
void
test_meta_deprecated_unused_is_silent(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_unused", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* Every call warns — warnings accumulate rather than sticking at the first. */
void
test_meta_deprecated_warns_per_call(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_two_calls", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* A call from INSIDE a deprecated task does not warn: code on its way out may
 * call its deprecated peers without drowning the caller who hasn't migrated. */
void
test_meta_no_warning_inside_deprecated(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, check_case("deprecated_from_deprecated", &diags, NULL));
    /* Only main's call to relay warns; relay's call to send does not. */
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("task 'relay' is deprecated: also gone", w->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* The use-site walk reaches a struct method's body, and a `spawn`ed call. */
void
test_meta_deprecated_use_sites(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_in_method", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("task 'helper' is deprecated: gone soon", w->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_spawn", &diags, NULL));
    w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("task 'worker' is deprecated: gone soon", w->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A call in a DEFAULT PARAMETER VALUE is a use site too — it lives on the param
 * node, not in the body, so the walk must reach it. */
void
test_meta_deprecated_in_default_arg(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_default_arg", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("task 'old' is deprecated: gone soon", w->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #273 Blocker 1: a deprecated call reached through a `@macro`
 * expansion warns at the CALL SITE (the `@use_old()` line), not the macro's
 * own in-body `print(old_task())` line -- see the case's own doc comment in
 * meta.velo. warn_uses reports a node's plain line/col with no path
 * (velo_lang_diag_add, NULL path -- "the file being compiled"), and the
 * template tier's node.line/node.col are the invocation's position
 * (restored by the #273 review fix; struct velo_macro_expansion, opaque
 * outside typecheck.c, is what keeps this working without meta.c ever
 * needing to know a node was expanded at all). Computed from the case
 * source the same way test_lang_codegen.c's assert_fault_position does, so
 * a reflow of the case cannot leave this pinning nothing. */
void
test_meta_deprecated_call_inside_macro_reports_call_site(void)
{
    char *src = velo_case("meta", "deprecated_call_inside_macro_expansion");
    TEST_ASSERT_NOT_NULL(src);
    const char *needle = "@use_old()";
    const char *at = strstr(src, needle);
    TEST_ASSERT_NOT_NULL_MESSAGE(at, "the case no longer holds the needle");
    TEST_ASSERT_NULL_MESSAGE(strstr(at + strlen(needle), needle),
                             "more than one candidate site in the case");
    uint32_t want_line = 1;
    uint32_t want_col = 1;
    for (const char *q = src; q < at; q++) {
        if (*q == '\n') {
            want_line++;
            want_col = 1;
        } else {
            want_col++;
        }
    }
    free(src);

    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        check_case("deprecated_call_inside_macro_expansion", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("task 'old_task' is deprecated", w->msg);
    TEST_ASSERT_NULL_MESSAGE(w->path, w->msg);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(want_line, w->line, w->msg);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(want_col, w->col, w->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* The same attribute twice is an error: the second one's arguments would be
 * silently dead. */
void
test_meta_duplicate_attribute(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("duplicate_attribute", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("duplicate attribute '@deprecated'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A MODULE can be deprecated: the attribute goes above its docstring, which is
 * its anchor. Running one directly is a use of it, so it warns — once, at the
 * top of the file. Its tasks do NOT each warn at their call sites. */
void
test_meta_module_deprecated(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("module_deprecated", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    /* No module name in the message: the rendered diagnostic names the file. */
    TEST_ASSERT_EQUAL_STRING("this module is deprecated: use newmod instead",
                             w->msg);
    TEST_ASSERT_EQUAL_UINT32(1, w->line);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("module_deprecated_bare", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "this module is deprecated",
        only_diag(&diags, VELO_LANG_SEVERITY_WARNING)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A task of a DEPRECATED MODULE is code on its way out too, so its calls to
 * deprecated peers do not warn — the same rule as a call from inside a
 * deprecated task. Only the module warning is left. */
void
test_meta_no_warning_inside_deprecated_module(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, check_case("module_deprecated_calls_peer", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_STRING("this module is deprecated: whole module is going",
                             diags.items[0].msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A module's attributes are validated like a task's — and the placement rule is
 * the table's, so a form may be allowed on one and not the other. */
void
test_meta_module_attribute_errors(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("module_unknown_attribute", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("unknown attribute '@bogus'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case("module_duplicate_attribute", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("duplicate attribute '@deprecated'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A deprecated module deprecates the tasks it declares: each records it in its
 * own velo_task_info_t (the module records it in its own info too). */
void
test_meta_module_deprecated_marks_tasks(void)
{
    char *src = velo_case("meta", "module_deprecated");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &compiled, NULL));

    TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, compiled.info.stability);
    TEST_ASSERT_EQUAL_STRING("use newmod instead",
                             compiled.info.deprecated_msg);
    for (size_t i = 0; i < compiled.count; i++) {
        const velo_task_info_t *info =
            velo_lang_program_task_info(&compiled, i);
        TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, info->stability);
        TEST_ASSERT_EQUAL_STRING("use newmod instead", info->deprecated_msg);
    }

    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* Precedence, most specific first: a task's own attribute, then its own
 * docstring `@deprecated` tag, then the module's attribute. An inherited module
 * message must not clobber the task's own — the module says the file is going,
 * the task says what to use instead, which is the more useful of the two. */
void
test_meta_module_does_not_clobber_task_tag(void)
{
    char *src = velo_case("meta", "module_deprecated_task_tag_wins");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &compiled, NULL));

    for (size_t i = 0; i < compiled.count; i++) {
        const velo_task_info_t *info =
            velo_lang_program_task_info(&compiled, i);
        /* Every task is deprecated (the module is), but the one that stated its
         * own reason keeps it. */
        TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, info->stability);
        if (strcmp(info->name, "specific") == 0) {
            TEST_ASSERT_EQUAL_STRING("use specific_v2 instead",
                                     info->deprecated_msg);
        } else if (strcmp(info->name, "plain") == 0) {
            TEST_ASSERT_EQUAL_STRING("whole module is going",
                                     info->deprecated_msg);
        }
    }
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* --warnings-as-errors rejects the program a deprecation warning would
 * otherwise only annotate. */
void
test_meta_deprecated_promoted(void)
{
    const velo_lang_diag_policy_t promote = {.warnings_as_errors = true};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("deprecated_call", &diags, &promote));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR,
                          velo_lang_diag_severity(&diags.items[0], &promote));
    velo_lang_diag_list_destroy(&diags);

    /* --notes-as-errors does not promote a warning. */
    const velo_lang_diag_policy_t notes = {.notes_as_errors = true};
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("deprecated_call", &diags, &notes));
    velo_lang_diag_list_destroy(&diags);
}

/* A malformed attribute is an ERROR — the program is rejected, on every
 * backend (the pass runs inside the shared type check). */
void
test_meta_malformed_attribute_is_an_error(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("unknown_attribute", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("unknown attribute '@bogus'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("too_many_args", &diags, NULL));
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("non_string_arg", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@deprecated' takes a string literal",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A decorator may precede a task or a struct (structs carry `@derive`). A
 * decorator that belongs elsewhere — `@deprecated` above a struct — now PARSES
 * and is rejected by the meta layer with a position error naming where it goes,
 * not the generic parse error it used to get before struct decorators existed.
 */
void
test_meta_attribute_placement(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("attribute_on_struct", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@deprecated' cannot be used here: it belongs above the task or "
        "module it decorates",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A program with no attributes raises nothing: the meta pass is a no-op. */
void
test_meta_no_attributes(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("no_attributes", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* `@deprecated` is the source of truth for the task's velo_task_info_t: the
 * compiler records the stability level AND the message, so the runtime's task
 * self-description agrees with the compile-time warning. */
void
test_meta_deprecated_reaches_task_info(void)
{
    char *src = velo_case("meta", "deprecated_call");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    /* The RECORDING checker: the bytecode compiler selects typed opcodes from
     * each node's resolved static type, so it needs the type arena (kept alive
     * until after the compile, like every backend does). */
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));

    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &compiled, NULL));
    bool seen_send = false;
    bool seen_v2 = false;
    for (size_t i = 0; i < compiled.count; i++) {
        const velo_task_info_t *info =
            velo_lang_program_task_info(&compiled, i);
        TEST_ASSERT_NOT_NULL(info);
        if (strcmp(info->name, "send") == 0) {
            seen_send = true;
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, info->stability);
            TEST_ASSERT_EQUAL_STRING("use send_v2 instead",
                                     info->deprecated_msg);
        } else if (strcmp(info->name, "send_v2") == 0) {
            seen_v2 = true;
            /* Not deprecated: nothing claimed. */
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_UNSPECIFIED, info->stability);
            TEST_ASSERT_NULL(info->deprecated_msg);
        }
    }
    TEST_ASSERT_TRUE(seen_send);
    TEST_ASSERT_TRUE(seen_v2);

    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* --- the ACTIONS: `@name(...)`, the `@` forms that decorate nothing ---------
 */

/* `@compile_note("msg")` reports its message, verbatim, where it is written —
 * and the program still compiles. Under --notes-as-errors it does not: an
 * action's severity is a real tier, subject to the same driver policy. */
void
test_meta_compile_note(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("compile_note", &diags, NULL));
    const velo_lang_diag_t *n = only_diag(&diags, VELO_LANG_SEVERITY_NOTE);
    TEST_ASSERT_EQUAL_STRING("a remark from the compiler", n->msg);
    TEST_ASSERT_EQUAL_UINT32(2, n->line); /* the attribute's own line */
    TEST_ASSERT_EQUAL_UINT32(1, n->col);
    velo_lang_diag_list_destroy(&diags);

    const velo_lang_diag_policy_t promote = {.notes_as_errors = true};
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("compile_note", &diags, &promote));
    velo_lang_diag_list_destroy(&diags);
}

void
test_meta_compile_warning(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("compile_warning", &diags, NULL));
    const velo_lang_diag_t *w = only_diag(&diags, VELO_LANG_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_STRING("this path is unmaintained", w->msg);
    TEST_ASSERT_EQUAL_UINT32(2, w->line);
    velo_lang_diag_list_destroy(&diags);
}

/* `@compile_error("msg")` rejects the program, saying exactly what it was
 * given — no wrapping, no "attribute" boilerplate: the author wrote the
 * diagnostic. */
void
test_meta_compile_error(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("compile_error", &diags, NULL));
    const velo_lang_diag_t *e = only_diag(&diags, VELO_LANG_SEVERITY_ERROR);
    TEST_ASSERT_EQUAL_STRING(
        "the matrix backend is not implemented on this target", e->msg);
    TEST_ASSERT_EQUAL_UINT32(2, e->line);
    velo_lang_diag_list_destroy(&diags);
}

/* An action fires as the compiler READS it, which is BEFORE the type check —
 * so the `@compile_error` guarding a stub is what the author is told, not the
 * type errors of the stub it guards. This is the whole reason the action pass
 * runs at the front of the check rather than at the back with the decorators.
 */
void
test_meta_compile_error_precedes_the_check(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case("compile_error_beats_type_error", &diags, NULL));
    /* The body below returns a string from an `-> int` task. If the check had
     * run first, THAT is the error this would carry. */
    TEST_ASSERT_EQUAL_STRING("no matrix backend on this target",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* Actions fire in source order — including one at the end of the file, with no
 * declaration after it to attach to (an action attaches to nothing). */
void
test_meta_actions_fire_in_source_order(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("actions_in_source_order", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_EQUAL_STRING("first", diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(2, diags.items[0].line);
    TEST_ASSERT_EQUAL_STRING("second", diags.items[1].msg);
    TEST_ASSERT_EQUAL_UINT32(8, diags.items[1].line); /* after `task main` */
    velo_lang_diag_list_destroy(&diags);
}

/* The bracket is the whole distinction between the two `@` forms, so each
 * mis-bracketing gets the error that fits it: an ACTION in a decorator slot
 * decorates nothing (the position is wrong), while a DECORATOR written with
 * parens attaches to something perfectly well (only the bracket is wrong). */
void
test_meta_wrong_form(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("action_in_decorator_form", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@compile_error' is an action and decorates nothing: write it as "
        "'@compile_error(...)' among the declarations, where it fires",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("decorator_in_action_form", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@deprecated' is a decorator: write "
                             "'@deprecated[...]', which attaches "
                             "to the declaration below it",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    /* Above the module docstring is the MODULE's decorator slot. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("action_above_docstring", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@compile_note' is an action and decorates nothing: write it as "
        "'@compile_note(...)' among the declarations, where it fires",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A malformed action is an error, and the TABLE is what says so: the name, the
 * argument count, the argument type — and, since no attribute declares a
 * keyword argument yet, any keyword argument at all (the grammar accepts them,
 * for the
 * `@extern[header="matrix.h"]` to come). */
void
test_meta_malformed_action(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("unknown_action", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("unknown attribute '@bogus'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("action_no_args", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@compile_note' takes exactly 1 argument, but 0 were given",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("action_non_string_arg", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@compile_note' takes a string literal",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("unknown_keyword_arg", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@deprecated' takes no keyword arguments, but 'header' was given",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* `@extern` is the first attribute to DECLARE keyword keys, so its bracket is
 * validated against them: an undeclared key, a non-string value, a repeated
 * key, and a positional argument are each rejected at the surface. (The
 * per-position required set is the meaning pass's job, checked separately.) */
void
test_meta_extern_surface(void)
{
    velo_lang_diag_list_t diags;

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_unknown_keyword", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@extern' has no keyword 'bogus'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    /* The malformed value rides on `lib=`, not `header=` — see the case's own
     * comment in meta.velo: a malformed `header=` is invisible to the surface
     * pass this row means to pin, because the now-body-less case routes
     * through check_extern_task's required-key reader FIRST, which reads a
     * wrongly-typed header as ABSENT rather than present-but-wrong-typed. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_non_string_value", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@extern[lib=...]' takes a string literal",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_duplicate_keyword", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@extern' has duplicate keyword 'header'",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_positional_arg", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@extern' takes only keyword arguments (e.g. header=\"...\"), not a "
        "positional one",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    /* The acceptance half: a well-formed `@extern` with all three keys is
     * accepted (check_case returns SUCCESS — a rejected key would return
     * VELO_ERROR_LANG_TYPE), so `name`/`lib` are exercised on the happy path.
     */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("extern_accepted", &diags, NULL));
    velo_lang_diag_list_destroy(&diags);
}

/* The `@extern` runtime declarations (gitea #33 / S5): `ticks=` — the
 * language's first INT-valued attribute kwarg — and `runtime=`. The surface
 * arm (literal kind) and each meaning rule (docs/scheduler-scale.md's
 * explicit illegal set, plus the two position fences) gets its own row, per
 * the guard-table discipline: a rule without its own pin is invisible to
 * the suite. */
void
test_meta_extern_runtime_declarations(void)
{
    velo_lang_diag_list_t diags;

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_ticks_non_int", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING("'@extern[ticks=...]' takes an integer literal",
                             only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_runtime_bad_value", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@extern' runtime= is \"complex\" (long-running: dispatched to a "
        "dedicated scheduler) or \"noreturn\" (a mainloop runner), not "
        "\"fast\"",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case("extern_ticks_with_runtime", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@extern' ticks= cannot combine with runtime=: a declared constant "
        "cost contradicts a long-running runtime — declare one or the other",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_ticks_zero", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@extern' ticks= takes a positive cost bound (a ~constant-time "
        "declaration, not for O(n)-or-worse functions)",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("extern_runtime_on_struct", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@extern' runtime= is for a function (a call's dispatch class / "
        "cost), not a struct",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case("extern_runtime_on_coroutine", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "a coroutine '@extern' takes no runtime= (it is spawned as a module "
        "task, never dispatched as a call)",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case("extern_noreturn_requires_none", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "a runtime=\"noreturn\" '@extern' returns None: a value from a "
        "function that never returns is unreachable by construction",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case("extern_noreturn_out_param", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "a runtime=\"noreturn\" '@extern' never returns, so it cannot carry "
        "an 'Out[T]' parameter (its fill would never become observable)",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);

    /* Acceptance: each declaration alone, well-formed and body-less. */
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("extern_runtime_accepted", &diags, NULL));
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          check_case("extern_ticks_accepted", &diags, NULL));
    velo_lang_diag_list_destroy(&diags);
}

/* The RECORDED values, read the way S6/S7 will read them (review: the
 * recording was WRITE-ONLY — deleting `out->ticks = ticks;` left the whole
 * suite green, so a wrong recording would ship invisibly into the dispatch
 * slices; the validation rules were pinned, the recorded value was not).
 * Parse the accepted shapes and assert the struct's fields directly, the
 * priority-names test's own idiom. */
void
test_meta_extern_runtime_recorded_values(void)
{
    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"a.h\", name=\"step\", lib=\"libx.so\", "
        "runtime=\"complex\"]\n"
        "task step() -> i32\n"
        "\n"
        "@extern[header=\"a.h\", name=\"serve\", lib=\"libx.so\", "
        "runtime=\"noreturn\"]\n"
        "task serve() -> None\n"
        "\n"
        "@extern[header=\"a.h\", name=\"clamp\", lib=\"libx.so\", ticks=12]\n"
        "task clamp(v: i32) -> i32\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    int seen = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        velo_lang_meta_extern_t ext;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lang_meta_extern(d, &ext, NULL));
        if (d->text_len == 4 && memcmp(d->text, "step", 4) == 0) {
            TEST_ASSERT_EQUAL_INT(VELO_LANG_EXTERN_RT_COMPLEX, ext.runtime);
            TEST_ASSERT_EQUAL_INT64(0, ext.ticks); /* undeclared */
            seen++;
        } else if (d->text_len == 5 && memcmp(d->text, "serve", 5) == 0) {
            TEST_ASSERT_EQUAL_INT(VELO_LANG_EXTERN_RT_NORETURN, ext.runtime);
            seen++;
        } else if (d->text_len == 5 && memcmp(d->text, "clamp", 5) == 0) {
            TEST_ASSERT_EQUAL_INT(VELO_LANG_EXTERN_RT_INLINE, ext.runtime);
            TEST_ASSERT_EQUAL_INT64(12, ext.ticks);
            seen++;
        }
    }
    TEST_ASSERT_EQUAL_INT(3, seen);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* --- the compile-time EXPRESSIONS: `@typeof` / `@typename`, and `@if` ------
 */

/* `@typeof(a)` stands where a type does, and IS that type: `b` is an int, so it
 * takes an int's arithmetic. */
void
test_meta_typeof_annotation(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("typeof_annotation", &v));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

/* `@typename(x)` folds to the NAME of x's static type, as a string literal —
 * including a container's full spelling. The case matches the folded text
 * against the expected spelling and returns 1 + 2 when both agree. */
void
test_meta_typename_folds(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("typename_folds", &v));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i); /* "List[str]" and "int", both exact */
}

/* `@if` picks its arm at compile time — the `@elif` chain, `!=`, `and`/`not`,
 * and a nominal (struct) type all decide the same way. */
void
test_meta_if_selects_an_arm(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"meta_if_selects", 1},
        {"meta_if_elif", 2},
        {"meta_if_bool_ops", 6},
        {"meta_if_ne", 8},
        {"meta_if_struct_type", 3},
        /* A PARAMETERISED type: list[int] is not list[str], so the element
         * type is part of the identity `@typeof` compares. */
        {"meta_if_parameterised_type", 2},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* THE POINT OF THE WHOLE FEATURE: the arm that is not taken is never TYPE-
 * CHECKED. The dead `@else` here returns `a.nope` — a field access on an int,
 * which would be an error if the arm existed at all. The program compiles and
 * runs, so it did not. */
void
test_meta_if_dead_arm_is_not_checked(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("meta_if_dead_arm_unchecked", &v));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

/* No arm taken and no `@else`: the statement vanishes — the code that follows
 * it runs as if it had never been written. */
void
test_meta_if_no_arm_taken(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("meta_if_no_arm_taken", &v));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

/* SPECIALISATION INSIDE A GENERIC — the thing the `@` layer was built toward.
 *
 * `@typeof(x)` in a generic body is the type THIS INSTANTIATION binds, because
 * the body is now checked once per instantiation, against its own copy. So one
 * source task compiles to different code per type, and — the part that matters
 * — THE ARM THAT LOSES IS NEVER TYPE-CHECKED. `pick[T]` has `x + 1` in one arm
 * and `len(x)` in the other; neither is valid for both types, and both compile.
 *
 * This is the static replacement for the runtime type test the language
 * dropped. */
void
test_meta_typeof_specialises_a_generic(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"typeof_generic", 47},         /* 41+1 (int arm) + len("hello") */
        {"typeof_generic_dead_arm", 6}, /* 1+1 (int arm) + len("abcd") */
        {"typename_generic", 3},        /* "int" and "List[str]", both exact */
        {"typeof_generic_operand", 1},  /* `a == b` is a bool in the clone */
        /* The struct-side twin: a generic STRUCT's method folds per clone. */
        {"typeof_generic_struct_method", 47}, /* 41+1 + len("hello") */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* The provisional return-inference pass must not EXPAND. It re-walks a body
 * with the type environment still INCOMPLETE (a forward-referenced task's
 * return type is not known yet), so the arm it selects can be the wrong one —
 * and splicing that guess would make it permanent, leaving the program's
 * meaning dependent on DECLARATION ORDER. Silently: both backends would agree
 * on the wrong answer, so no codegen-parity case could ever catch it.
 *
 * These two cases are the SAME program with the callee declared after / before
 * its caller. They must agree. */
void
test_meta_if_survives_the_inference_pass(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("meta_if_forward_ref", &v));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);

    v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("meta_if_backward_ref", &v));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i); /* the SAME answer, either order */
}

/* CLAUDE.md's rule: a new construct must be walked through EVERY block context,
 * in BOTH backends. `@if` is spliced away in the front end, so neither backend
 * ever sees it — but the STATEMENTS it splices land in whatever block it stood
 * in, and each of those has its own rules (a `with Domain()` block has an
 * allow-list on both backends; a match arm, a `finally`, a method body all have
 * their own walks). Each of these runs the program and checks the answer. */
void
test_meta_if_in_every_block_context(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"meta_if_nested", 1},
        {"meta_if_in_loops", 3},
        {"meta_if_in_if", 5},
        {"meta_if_in_method", 9},
        {"meta_if_in_with_file", 7},
        /* the with-file desugar's block — the
           try context died with the removal */
        {"meta_if_in_match", 7},
        {"meta_if_in_domain", 42},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
    /* meta_if_in_with_file writes into the CWD (a RELATIVE path — Windows has
     * no /tmp); do not leave it behind. */
    (void)remove("velo_meta_if_wf.tmp");
}

/* `@typeof` REWRITES itself into the annotation that spells its type — and a
 * later pass RESOLVES that annotation again (the driver checks; then each
 * backend re-checks). So a wrong spelling is not cosmetic: it is a hard error
 * on that second pass, with no source position left to blame.
 *
 * All three spelling bugs found here were in kinds nobody thinks about. A
 * future has no annotation name AT ALL. A two-parameter generic struct keeps
 * its second argument where a dict keeps its KEY — opposite orders. And a
 * function type is spelled by its SHAPE rather than a name, so a rewrite that
 * copied only the fields a NAMED type uses produced a nameless node.
 *
 * Hence: every kind, and the 13 `@typename` comparisons pin each spelling
 * EXACTLY, not merely "resolvable". */
void
test_meta_typeof_round_trips_every_type(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("typeof_round_trip_every_kind", &v));
    TEST_ASSERT_EQUAL_INT64(15, v.as.i); /* 14 exact names, + fn2(0) == 1 */

    /* …and a type with NO spelling says so, rather than emitting a tree that
     * fails later. */
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("typeof_unspellable", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@typeof' cannot name this type ('future') — it has no spelling as an "
        "annotation",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A monomorphized clone reports the name the PROGRAMMER wrote. The symbol a
 * backend emits is mangled (`velo_user_describe__int`) because C needs an
 * identifier — but `ps` and `proc` should say what the source says, so
 * velo_task_info_t carries `describe[int]`. The mangling is the backend's
 * business, not the operator's. */
void
test_meta_clone_reports_its_source_name(void)
{
    char *src = velo_case("meta", "typeof_generic");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));

    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &compiled, NULL));
    bool saw_int = false;
    bool saw_str = false;
    bool saw_generic = false;
    for (size_t i = 0; i < compiled.count; i++) {
        const velo_task_info_t *info =
            velo_lang_program_task_info(&compiled, i);
        TEST_ASSERT_NOT_NULL(info);
        if (strcmp(info->name, "describe[int]") == 0) {
            saw_int = true;
        } else if (strcmp(info->name, "describe[str]") == 0) {
            saw_str = true;
        } else if (strcmp(info->name, "describe") == 0) {
            saw_generic = true; /* the generic itself must NOT survive */
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw_int, "describe[int]");
    TEST_ASSERT_TRUE_MESSAGE(saw_str, "describe[str]");
    TEST_ASSERT_FALSE_MESSAGE(saw_generic,
                              "the generic original reached the backend");

    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* `@has_field(T, "name")` folds to whether the type declares that FIELD — as
 * an `@if` condition (bare, or under 'and'/'not'), and in a VALUE position,
 * where it rewrites into a bool literal. A field the struct does not declare,
 * and a non-struct type (which simply has no fields), are false — not errors.
 * A METHOD is not a field. */
void
test_meta_has_field(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"has_field_basic", 3},
        {"has_field_as_value", 3},
        {"has_field_non_struct", 1},
        {"has_field_method_not_field", 0},
        /* gitea #734: the refinement is part of the declared type */
        {"has_field_refined_type_distinct", 101},
        {"has_method_refined_signature_distinct", 101},
        /* gitea #736: the meta layer's type `==` counts a refinement too */
        {"field_type_refined_compare_distinct", 1101},
        {"field_type_refined_container_element_compare", 101},
        /* a generic struct's type ARGUMENTS count too (Box[int] != Box[str]) */
        {"field_type_generic_arg_compare", 10},
        /* a `@typeof(x) == Box[int]` operand resolves a temporary generic
         * spelling: ASan pins that it is not freed under a recorded use */
        {"typeof_generic_struct_compare", 3},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* THE GENERICS API `@has_field` exists for: field-directed specialisation.
 * Each clone folds its own answer, so `@if @has_field(@typeof(x), "name"):`
 * selects a different arm per instantiation — and the losing arm is never
 * type-checked (`x.name` on the field-less struct would be an error, in an
 * arm that does not exist for that clone). */
void
test_meta_has_field_specialises_a_generic(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("has_field_generic", &v));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

/* `@has_method(T, "name")` — `@has_field`'s twin for behavior: true only for
 * a struct that declares the method; a field is not a method and a method is
 * not a field; and inside a generic each clone dispatches on its own T's
 * capabilities, the losing arm never checked. */
void
test_meta_has_method(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("has_method_basic", &v));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);

    v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("has_method_generic", &v));
    TEST_ASSERT_EQUAL_INT64(300, v.as.i); /* 27+273 (kelvin arm) + 0 */
}

/* The optional THIRD argument of `@has_method`: the SIGNATURE the method must
 * also match — a function type, self excluded (the shape a call sees).
 * Declared-but-different is false, the same as absent (name alone is not "the
 * right method"); and a generic struct's method signature reads with THIS
 * instance's arguments, so Box[int]'s `get` is `() -> int` and only that
 * clone takes the arm. */
void
test_meta_has_method_signature(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("has_method_signature", &v));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);

    v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("has_method_signature_generic", &v));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i); /* 40 (Box[int] arm) + 0 + 2 */

    /* Signature matching sees the method's CHECKED return type (the
     * fixpoint epic): an unannotated method whose return the checker
     * inferred matches the signature its call sites see — `() -> int`
     * answers true for an inferred-int `get`, where the pre-inference rule
     * read only the written annotation and answered false. The old
     * declared-only pin dated from when an unannotated method was
     * UNUSABLE; one method with two return types (call site int,
     * @has_method none) is the outcome this re-pin forbids. 101 = the
     * signature arm (100) + the name-only arm (1). */
    v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("has_method_sig_unannotated_ret", &v));
    TEST_ASSERT_EQUAL_INT64(101, v.as.i);
}

/* …and `@has_field`'s: the field's declared TYPE must also match —
 * `@has_field(T, "value", int)` is the short spelling of the
 * has_field-and-field_type guard, per instantiation. */
void
test_meta_has_field_typed(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("has_field_typed", &v));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i); /* 7 + 30 (Box[int]) + 0 + 5 */
}

/* `@field_type(T, "name")` — the declared type of that field, standing where
 * a type does: an annotation, or an `@if` comparison. A generic struct's
 * field reads with THIS instance's arguments (Box[int].value is an int). And
 * the GUARD PATTERN: compile-time 'and' short-circuits, so a false
 * `@has_field` keeps the `@field_type` beside it from folding for the very T
 * that would make it an error. */
void
test_meta_field_type(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"field_type_basic", 42},
        {"field_type_generic_struct", 42},
        {"field_type_guarded", 42},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* `@compile_assert(cond, "msg")` — the CHECKED action: a holding assert is
 * invisible (the program compiles and runs), a failing one rejects the
 * program with the author's message verbatim, like `@compile_error`. */
void
test_meta_compile_assert(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("compile_assert_holds", &v));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);

    /* CONSTANT INT ARITHMETIC in a compile-time condition, and the reason this
     * case returns a NUMBER rather than just compiling: each assert is paired
     * with the same expression at run time, so 0 means the folder and the
     * evaluator that RAN it agree. They would not by default -- velo's `//`
     * floors where C truncates and its `%` takes the divisor's sign -- and two
     * evaluators disagreeing about one expression is the divergence class this
     * folder exists to keep to ONE evaluator.
     *
     * THIS IS THE VM HALF ONLY. run_case() runs the bytecode VM, so "the
     * backend" here is one of two; the native half is
     * assert_codegen_in_group("meta", "compile_assert_const_arith") in
     * test_lang_codegen.c, which compiles and RUNS the emitted C and diffs it
     * against this.
     *
     * Precisely what the pair separates: the folder is ONE front-end function
     * that both backends share, so it cannot diverge per backend. What can
     * diverge is the folder's constant versus each backend's RUNTIME answer --
     * so the two pins together cover folder-vs-VM (here), folder-vs-native and
     * VM-vs-native (there). A native runtime whose `//` truncated where the
     * folder floors passes THIS test and fails that one. */
    /* A `@sizeof` INSIDE the arithmetic, not merely as a whole operand -- the
     * capability gained when try_fold_int absorbed the `@` forms and the
     * evaluator stopped being two layers. `@sizeof(Point) * 2 == 16` was a
     * compile error before that. */
    velo_lang_cell_t sz = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("sizeof_inside_arithmetic", &sz));
    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        16, sz.as.i, "a @sizeof inside arithmetic folded to the wrong number");

    velo_lang_cell_t a = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("compile_assert_const_arith", &a));
    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        0, a.as.i,
        "the compile-time folder disagreed with the runtime on // or %");

    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, check_case("compile_assert_field_type", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("compile_assert_fails", &diags, NULL));
    const velo_lang_diag_t *e = only_diag(&diags, VELO_LANG_SEVERITY_ERROR);
    TEST_ASSERT_EQUAL_STRING("P must carry an id for the registry", e->msg);
    TEST_ASSERT_EQUAL_UINT32(5, e->line); /* the assert's own line */
    velo_lang_diag_list_destroy(&diags);
}

/* `@field(x, "name")` folds to the VALUE of that field — the member access
 * `x.name`, its own value and type — so no backend sees a meta node. */
void
test_meta_field(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_case("field_basic", &v));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

/* `@sizeof(T)` / `@sizeof(x)` folds to the storage size, in bytes, of a value
 * of that type — a scalar's, or a struct's RECORD, laid out by C's rules
 * (each field at its own alignment, the whole rounded to the widest). Its
 * argument is a type or an expression, and the two are told apart by shape.
 *
 * These run the PROGRAM: the fold's claim is about the number the running
 * program carries, not about the checker's verdict. */
void
test_meta_sizeof_folds(void)
{
    static const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"sizeof_scalars", 25},              /* 8 + 8 + 1 + 8 */
        {"sizeof_struct_and_variable", 32},  /* 16 by type + 16 by variable */
        {"sizeof_padding_and_pointers", 21}, /* enum 4 + padded 16 + unit 1 */
        {"sizeof_compile_assert_and_if", 7}, /* the size chose the arm */
        /* Inside a GENERIC body, ask through the value: each clone folds its
         * own answer (8 + 1 + 16). */
        {"sizeof_in_a_generic_body", 25},
        /* Every shape of the comparison fold: the literal on the LEFT, two
         * `@sizeof`s against each other, and a negated literal. */
        {"sizeof_comparison_forms", 7},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* What `@sizeof` REFUSES, and why it refuses rather than guessing: the folded
 * number is baked into both backends, so a type whose storage this model does
 * not describe must be an error at the `@sizeof`, not a plausible constant.
 * Each message names the type, and a struct's names the part that stopped it.
 */
void
test_meta_sizeof_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        /* A container is a pointer to storage the model does not describe. */
        {"sizeof_refuses_container", "storage size of List[int]"},
        /* A generic struct is laid out per instantiation. */
        {"sizeof_refuses_generic_struct", "not modelled yet"},
        /* An `@extern` struct's layout is its C header's; what this model
         * could describe is the velo mirror, whose fields differ in width from
         * the ones the header declares. */
        {"sizeof_refuses_extern_struct", "a C type its header lays out"},
        /* …and the same one level down: an opaque handle FIELD is a C pointer
         * whose width belongs to the target, so any number this model guesses
         * is one the VM would carry silently where it is wrong. */
        {"sizeof_refuses_extern_handle_field",
         "field 'h' is Meta, an '@extern' struct"},
        /* A by-VALUE aggregate field — named, since it is what stopped it. */
        {"sizeof_refuses_unlaid_field", "field 'p' is Tuple[int, str]"},
        /* An int is not a type. */
        {"sizeof_in_a_type_position", "'@sizeof' is an int, not a type"},
        /* A compile-time condition folds; a runtime operand cannot. Note the
         * needle says "constant int expression", not "int literal": since the
         * folder took ordinary arithmetic, `@sizeof(H) == 4 + 4` is legal, so
         * "literal" would have under-described what this arm accepts. */
        {"sizeof_compared_with_a_runtime_value",
         "must be a constant int expression or another '@sizeof'"},
        /* ...and a literal that does not FIT an int64 is a different fault
         * with its own message. Falling through to the needle above would be
         * false advice about the wrong operand -- which is precisely what the
         * folder's rewiring did until this pinned it. */
        {"sizeof_compared_with_a_bad_literal", "invalid integer literal"},
        /* `@sizeof` folds; the CONDITION is not a comparison. A distinct
         * message, because "must fold at compile time" is false advice for an
         * expression that folds perfectly well. Unpinned until 2026-08-24,
         * when restructuring the arm that raises it could have deleted it
         * silently. */
        {"sizeof_not_compared", "a compile-time condition compares it"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE, check_case(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* WHERE the caret lands, which no message needle can pin.
 *
 * `@sizeof(H) == 1 + <too big>` reaches the folder with the caller holding the
 * `1`; reporting there blames an innocent operand, the very defect the
 * "invalid integer literal" diagnostic was added to stop. try_fold_int carries
 * the offending node out so the position is the literal's.
 *
 * The expected line/col are COMPUTED from the case source rather than written
 * as literals: a magic column would silently stop meaning anything the first
 * time someone reflowed the case, and this test would keep passing while
 * pinning nothing. */
void
test_meta_bad_literal_points_at_the_literal(void)
{
    static const char *kCase = "sizeof_compared_with_a_nested_bad_literal";
    static const char *kLit = "99999999999999999999";

    char *src = velo_case("meta", kCase);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, kCase);
    const char *lit = strstr(src, kLit);
    TEST_ASSERT_NOT_NULL_MESSAGE(lit, "the case no longer holds the literal");
    /* ...and it must be the ONLY one, or "the" position is ambiguous. */
    TEST_ASSERT_NULL_MESSAGE(strstr(lit + strlen(kLit), kLit),
                             "more than one candidate literal in the case");
    uint32_t want_line = 1;
    uint32_t want_col = 1;
    for (const char *q = src; q < lit; q++) {
        if (*q == '\n') {
            want_line++;
            want_col = 1;
        } else {
            want_col++;
        }
    }
    free(src);

    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case(kCase, &diags, NULL));
    const velo_lang_diag_t *d = only_diag(&diags, VELO_LANG_SEVERITY_ERROR);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(d->msg, "invalid integer literal"),
                                 d->msg);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(want_line, d->line,
                                     "wrong LINE for the bad literal");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        want_col, d->col,
        "the caret is not on the offending literal (the innocent-operand bug)");
    velo_lang_diag_list_destroy(&diags);
}

/* `@align[N]` gives a struct's record a C11 alignment — and, since C rounds a
 * type's size up to its alignment, a size to match. `@sizeof` reads the same
 * layout, so the two agree by construction rather than by coincidence. */
void
test_meta_align_raises_layout(void)
{
    static const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"align_raises_size_and_alignment", 65}, /* 64 padded + 1 */
        /* EQUAL to the natural alignment is granted, not refused — the
         * boundary the "may only raise" rule turns on. */
        {"align_equal_to_natural", 9}, /* 8, unchanged, + 1 */
        /* The one shape whose natural alignment is 1: a field-less struct,
         * whose placeholder member is a char. */
        {"align_one_on_a_field_less_struct", 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* What `@align` refuses. The surface rules are the meta layer's (a power of
 * two, within the cap, an int literal at all); that a request may only RAISE an
 * alignment needs the field types, so it is the checker's — and a struct whose
 * natural alignment is not modelled cannot be checked against at all, so it is
 * refused rather than granted on faith. */
void
test_meta_align_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        {"align_weaker_than_natural", "weaker than its natural alignment of 8"},
        /* A bare `@align` REACHES this reader with an empty argument list —
         * the table's arity check runs at the tail of the type check, this
         * reader in the main pass — so it must not index it. */
        {"align_without_an_argument", "takes an alignment"},
        {"align_not_a_power_of_two", "positive power of two"},
        {"align_over_the_cap", "capped at 4096 bytes"},
        {"align_not_an_integer", "takes an integer literal"},
        {"align_on_an_unmodelled_struct", "not modelled"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE, check_case(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* `@priority[BAND]` names the scheduler band a task's spawned instances are
 * queued in. A banded program runs and returns normally — what the band
 * actually DOES is an ORDER, which a result value cannot see; that is pinned by
 * examples/priority.velo, whose stdout is diffed between the two backends. */
void
test_meta_priority_runs(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("priority_orders_two_children", &v));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
}

/* What `@priority` refuses. The band names are the meta layer's whole rule —
 * this attribute has no checker half — so every one of these is reported by
 * velo_lang_meta_priority. */
void
test_meta_priority_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        {"priority_unknown_band", "cannot use band 'TURBO'"},
        /* The enum member a SPAWN SITE takes is not the decorator's spelling.
         */
        {"priority_qualified_band", "takes a bare band name"},
        /* Spelled as the enum members are: case matters. */
        {"priority_lowercase_band", "cannot use band 'low'"},
        /* An `@extern` task has no velo header to schedule — and used to
         * escape validation entirely, since check_task returns for a body-less
         * task before the reader ran. */
        {"priority_on_an_extern_task", "has no velo task header to schedule"},
        /* A spawn site's band is TaskPriority-typed: an int is refused, since
         * the bands are a named set and a number would be clamped silently. */
        {"spawn_priority_not_a_task_priority", "takes a TaskPriority, got int"},
        /* …and it must be the `velo` module's TaskPriority, not merely an enum
         * spelled that way: the member's VALUE reaches the scheduler. */
        {"spawn_priority_look_alike_enum", "this one is declared elsewhere"},
        /* A coroutine `@extern` child has no velo header either — both
         * backends dropped the clause silently until this refused it. */
        {"spawn_priority_on_a_coroutine_extern",
         "coroutine '@extern' spawn takes no 'priority'"},
        /* set_priority takes the same band type as a spawn site… */
        {"set_priority_wrong_type", "takes a TaskPriority, got int"},
        {"set_priority_arity", "takes exactly one argument"},
        /* …and is refused where there is no task to re-band: a generator body
         * runs inside its CONSUMER's task, and a dunder inside whatever task
         * rendered or compared the value. Both also lower natively as plain
         * functions with no task header, so refusing keeps the backends
         * agreeing instead of leaving a VM-only capability. */
        {"set_priority_in_a_generator", "has no band of its own"},
        {"set_priority_in_a_dunder", "dunder"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE, check_case(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* `@grad`'s whole refusal surface -- SINCE gitea #50 TM-S7 (DEC-TM-9) the
 * velo MACRO's (`stdlib/autograd.velo`), not the deleted C builtin's: the
 * DECORATED TASK's own shape, the straight-line BODY FENCE, and the
 * synthesis-time name collisions. Every one of tests/lang_cases/meta.velo's
 * `grad_*` cases still standing is named here, on the SAME check_case_
 * loaded/needle pattern as test_meta_autograd_refusals below (this
 * attribute, unlike `@priority`, is no longer validated outside the table
 * at all -- meta.c's `@grad` row is GONE; `@grad` now falls through to
 * `find_visible_macro` like any other item-macro name, resolved by
 * `from autograd import grad`, which is why this now goes through the
 * LOADER (check_case_loaded) rather than a bare check_case).
 *
 * TWELVE cases from the pre-TM-S7 table are GONE, not merely re-pointed,
 * each for a stated reason (grad_async_task is NOT among them -- an
 * earlier cut deleted it on a claim that turned out FALSE on review: the
 * C builtin refused an async task UNCONDITIONALLY, by name, before ever
 * walking its body, which was never a shared blind spot; `TaskDecl.
 * is_async` [ast.velo] closes the gap and the case is back below,
 * unmodified from the C-builtin era):
 * - grad_body_match/_park/_with_domain/_defer/_break/_continue/_select:
 *   each collapsed into the ONE shared "not curated by the 'ast' module"
 *   catch-all `autograd_body_opaque_generic` (tests/lang_cases/meta.velo)
 *   already pins -- the macro's coarser `ast.Stmt` reflection surface
 *   cannot tell these apart by name (autograd.velo's own `_ag_stmt_
 *   refusal` doc has the full argument), so their DISTINCT C-side texts
 *   have no macro-side equivalent to re-point at.
 * - grad_body_rhs_await/_rhs_spawn: an `await`/`spawn` expression is not a
 *   curated `ast.Expr` shape either, so it falls to `_ag_classify_rhs`'s
 *   OWN catch-all -- the exact text `autograd_body_bad_rhs` already pins.
 * - grad_malformed_invoke_form: was entirely about the `g_attrs` table's
 *   OWN position/form/arity validation (`velo_lang_meta_check`), gone with
 *   the row; the general item-macro system's own malformed-position class
 *   is already pinned (test_tc_macro_item_wrong_position_expr_rejected/
 *   _wrong_position_stmt_rejected, tests/lang_cases/typecheck.velo).
 * - grad_body_meta_if/_meta_for: `@if`/`@for` fold away BEFORE any checker
 *   (including this synthesis band) ever sees the tree (CLAUDE.md's `@`
 *   expansion invariant), so the shape these two cases wrote could never
 *   reach the fence under the macro at all -- not a class to re-point,
 *   the program state itself is unreachable by construction now. */
void
test_meta_grad_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        {"grad_no_tensor_param", "requires at least one Tensor parameter"},
        {"grad_wrong_return_type", "requires a task returning 'float'"},
        /* GENERAL item-macro mechanism now, not a grad-specific message —
         * every item macro refuses a generic decorated task the same way
         * (synthesize_item_macros_one_task's own first check). */
        {"grad_generic_task", "cannot decorate a generic task"},
        {"grad_bodyless_task", "requires a task with a body"},
        /* RE-ADDED (review follow-up): TaskDecl.is_async now reflects
         * node->flag, so this is refused unconditionally, before the body
         * is ever walked — the C builtin's exact text. */
        {"grad_async_task", "does not support an async task"},
        {"grad_kwonly_param", "must be an ordinary positional parameter"},
        /* The macro's message drops the C original's "(to differentiate, or
         * to ride the forward pass as a constant)" aside — a wording-only
         * gap, DEC-TM-9's own accepted class — needle shortened to the
         * shared substring. */
        {"grad_bad_param_type", "must be a Tensor or a scalar"},
        {"grad_rank_not_one", "differentiates a rank-1 or rank-2 Tensor only"},
        {"grad_int_dtype", "requires a float-storage Tensor"},
        {"grad_shape_not_literal", "extent is a literal integer"},
        /* gitea #113 (classifier C7) FLIPPED `grad_shape_too_large`, whose
         * `Tensor[F32, [64]]` is ordinary accepted velo now: the ceiling it
         * pinned was a bound on the UNROLLED sibling's size, not on
         * differentiation, and the reverse sweep is emitted as loops. The
         * case is gone from meta.velo with this row; what replaces it is
         * `grad_loop_extent_past_old_cap_exact` (codegen.velo), which
         * ACCEPTS a 33-element extent and checks the gradient it produces.
         * The extent's real legal range is the LANGUAGE's fact now, reported
         * by the checker at the annotation. */
        {"grad_body_loop", "may not contain a loop"},
        {"grad_body_branch", "may not contain a branch"},
        {"grad_body_call", "may not call another task or method"},
        /* the language broadcasts [n, d] + [d]; @grad does not yet */
        {"grad_bcast_rank1_rank2", "needs the same rank on both sides"},
        {"grad_bcast_rank2_rank1", "needs the same rank on both sides"},
        /* the language multiplies [M, K] by [K]; @grad does not yet */
        {"grad_matvec_operand", "right operand 'x' must be a tracked rank-2"},
        /* gitea #185 (DEC-TM-17): a non-differentiable scalar constant
         * call is admitted only for the explicit 'len'/'float'/'int' set
         * (and nested compositions of them); anything else falls to the
         * SAME shared catch-all `grad_body_call` pins above. */
        {"grad_const_call_unadmitted_name",
         "may not call another task or method"},
        {"grad_const_call_len_not_tensor",
         "may not call another task or method"},
        {"grad_const_call_len_nonzero_index",
         "may not call another task or method"},
        {"grad_const_call_float_of_local",
         "may not call another task or method"},
        /* gitea #186 review finding on #185: `len(<base>[0])` is admitted
         * only over a RANK-2 base -- a rank-1 base's `x[0]` is a scalar
         * element, not a row view, so it falls to the same shared
         * catch-all rather than the generic checker's own 'len() cannot
         * take float' message. */
        {"grad_const_call_len_rank1_row",
         "may not call another task or method"},
        {"grad_relu_bad_receiver", "must be a tracked Tensor"},
        {"grad_relu_bad_call_shape",
         "must be called on a single named tensor with no arguments"},
        {"grad_matmul_bad_call_shape",
         "must be called on a single named tensor with one named tensor "
         "argument"},
        {"grad_matmul_bad_left_operand",
         "left operand 'a' must be a tracked rank-2 Tensor"},
        {"grad_matmul_bad_right_operand",
         "right operand 'a' must be a tracked rank-2 Tensor"},
        {"grad_body_fail", "a fallible operation ('fail')"},
        {"grad_body_tryprop", "a fallible operation (postfix"},
        {"grad_body_bad_rhs",
         "must be initialized from a single named operation"},
        /* gitea #116 made `/` and a tensor-scalar mix LEGAL VELO, and gitea
         * #115 (classifier C9) is where `@grad` learns their VJPs: `y = w /
         * w` and `y = w * 2.0` are ordinary accepted velo now, pinned as
         * `grad_div_exact`/`grad_broadcast_mul_div_exact` (codegen.velo) —
         * both cases GONE from here, not merely re-pointed, since there is
         * no refusal left to name (the same class as `grad_shape_too_large`
         * FLIPPING under #113 above). A scalar broadcast's OWN scalar
         * operand is never differentiated, though, and CANNOT be a value
         * derived from tracked data within the body (no adjoint slot for
         * it) — review finding, added with this row: `n = w.sum(); z = w /
         * n` stays refused, `_ag_scalar_broadcast_source_ok`'s own text. */
        {"grad_body_scalar_derived",
         "may not use a value derived from tracked data"},
        /* gitea #119 (classifier C6) made a run-time ROW VIEW and a ROW RANGE
         * legal velo, so `@grad`'s op set is a fence around something the
         * checker now accepts rather than around something it already
         * refused — the same shape gitea #116's two rows above record. Both
         * stay refused BY NAME until #113/#115 give them VJPs: a macro that
         * silently mis-differentiated a view would be a wrong gradient, which
         * no parity case can see. The row view lands on the tensor-index
         * classifier's own message (the base is rank 2, not a tracked rank-1
         * tensor); the row range, being a SLICE node the classifier has no
         * arm for, falls to the catch-all. */
        {"grad_body_row_view", "must be a tracked rank-1 Tensor"},
        {"grad_body_row_range",
         "must be initialized from a single named operation"},
        {"grad_body_reassign", "may not contain a reassignment"},
        {"grad_body_return_not_ident", "must end with 'return <name>'"},
        {"grad_body_return_tensor", "must return a scalar local"},
        {"grad_name_collision", "already declared"},
        {"grad_out_param_collision", "already bound"},
        {"grad_out_param_collision_local", "already bound"},
        {"grad_body_return_not_last", "'return' must be its last statement"},
        /* gitea #113 (classifier C7): the loop nests the reverse sweep now
         * emits are the first FREE identifier this macro references
         * (`range`), and an item macro's renamer is textual — a body that
         * binds its own `range` used to produce
         * "'range___X___0' is not a function". */
        {"grad_body_binds_range", "may not bind a parameter or local"},
        {"grad_body_missing_initializer", "needs an initializer"},
        /* `w[0, 1]` (a MULTI-index on a rank-1 tensor) reflects as
         * `MultiIndex`, not `Index` — `_ag_classify_rhs`'s match has no
         * MultiIndex arm, so this now falls to the SAME final catch-all
         * `grad_body_bad_rhs` pins, not the C builtin's own distinct
         * plain-Index-arity message. */
        {"grad_body_index_bad_shape",
         "must be initialized from a single named operation"},
        {"grad_body_index_computed",
         "must be a simple index variable or an integer literal"},
        /* The macro's Block-case message drops the C original's
         * "('a, b = ...')" parenthetical (a wording-only gap, DEC-TM-9's
         * own accepted class) — needle shortened to the shared substring. */
        {"grad_body_with_file", "a destructuring assignment"},
        {"grad_body_destructure", "a destructuring assignment"},
        {"grad_body_pass_mid_body", "'pass'"},
        {"grad_body_spawn_stmt", "a call statement"},
        {"grad_body_comprehension",
         "must be initialized from a single named operation"},
        {"grad_body_coop_loop", "may not contain a loop"},
        /* a `parallel for` reflects as Opaque (gitea #458), so the refusal
         * is the coarse "this statement shape" wording */
        {"grad_body_parallel_loop", "may not contain this statement shape"},
        /* gitea #117 (classifier slice C4) added the four transcendental
         * kernels to the LANGUAGE; gitea #115 (classifier C9) is where
         * `@grad` learns their VJPs, so `grad_transcendental_refused`
         * (meta.velo's own end-of-file banner, `a.sigmoid()` called on a
         * SCALAR index read) is GONE from here — the shape that program
         * actually exercised was never "a call `@grad` refuses by name" in
         * the accepted sense: `sigmoid()` is a tensor-only method, so that
         * receiver is refused as "must be a tracked Tensor" regardless of
         * #115. The real accepted-now pin is `grad_sigmoid_fd`
         * (codegen.velo), which calls `.sigmoid()` on the tracked tensor
         * parameter itself. */
        /* gitea #114 (classifier C8, DEC-TM-14): `@grad` differentiates
         * EVERY Tensor parameter, so `@grad[constants=[x, y]]` is the
         * opt-out
         * (gitea #145 re-spelled it from `@grad_const[[x, y]]`) and these
         * five are its own refusals — a name that is not a
         * parameter, a name that is not a TENSOR parameter, marking them
         * all (nothing left to differentiate), and the two malformed
         * bracket shapes. The sixth is the out-parameter collision at the
         * SECOND tracked parameter: the check now runs inside a loop, and
         * one that only ever tested its first iteration would still pass
         * `grad_out_param_collision`.
         *
         * The two `*_too_many_tensor_params` rows are GONE rather than
         * re-pointed: the cap they pinned ("at most 3 constant Tensor
         * parameters") was the retired C builtin's fixed-size table, never
         * a property of differentiation, and the shape this slice exists
         * for is outside it — the dream's MLP loss declares six Tensor
         * parameters. A case asserting the refusal would now be asserting
         * the wrong behaviour. */
        {"grad_const_unknown_name", "is not a parameter of"},
        {"grad_const_not_tensor", "is not a Tensor parameter"},
        {"grad_const_all_constant", "nothing to differentiate"},
        {"grad_const_bracket_not_list", "must be a list of parameter names"},
        {"grad_const_bracket_not_name", "must be a parameter NAME"},
        {"grad_multi_out_param_collision",
         "gradient parameter 'b_grad' is already bound"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            check_case_loaded(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* `@autograd`'s refusal surface (gitea #50 TM-S5 + TM-S6,
 * docs/tensor-macro-design.md DEC-TM-8) -- the velo MACRO re-expression of
 * `@grad` above. Each needle mirrors the matching `grad_*` case's FACT
 * where the curated `ast` reflection can tell the shape apart (T6-1);
 * autograd.velo's own header documents the two shapes it structurally
 * cannot (an async task, a keyword-only/starred/defaulted parameter) and
 * the one shape it folds several of the builtin's distinct messages into
 * (any statement kind the `ast` module does not curate, all refused by one
 * shared message). Same check_case/needle pattern as
 * test_meta_grad_refusals. TM-S5's THREE "not yet supported" decline rows
 * for `relu()`/`sum()`/`matmul()` are GONE (not merely stale) — TM-S6 added
 * real support for all three (`tests/lang_cases/codegen/`'s
 * `autograd_cross_relu_exact`/`_sum_exact`/`_matmul_exact` are the positive
 * cross-oracle pins), so a case asserting they are declined would now be
 * asserting the WRONG behaviour; removing it is the fix, not a workaround.
 * gitea #144: TM-S7 made `@grad` itself the macro (`from autograd import
 * grad` + `@grad`), so a `grad_*` row and its `autograd_*` counterpart below
 * had come to pin the identical macro invocation twice; every row here
 * whose program was the same shape as a `grad_*` row (module docstring and
 * trivia aside) was deleted, keeping only the rows that pin a shape no
 * `grad_*` row does — see each remaining row's own comment. */
void
test_meta_autograd_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        /* gitea #144: the refusal rows that pinned the SAME shape as their
         * `grad_*` counterpart one-for-one (identical program modulo the
         * import name, since TM-S7 made `@grad` the macro itself) were
         * deleted here — the `grad_*` array above already pins each one.
         * What remains is every `autograd_*` row that pins a shape the
         * `grad_*` array does not: the macro's ADDITIONAL refusals (a
         * vararg param, a rank-3 tensor under the widened `Type.extents`,
         * an opaque/uncurated body statement) and the two rows that pin the
         * SAME rule from a genuinely different angle (see each row's own
         * comment). */
        /* gitea #50 TM-S7 (DEC-TM-9): `*args`/`**kwargs`, via
         * `Param.is_vararg` — an extension past DEC-TM-9's own two named
         * fields, closing the third shape `grad_classify_params` covers but
         * no `grad_*` case names (the C builtin has no vararg-param case). */
        {"autograd_vararg_param", "must be an ordinary positional parameter"},
        {"autograd_rank_too_high",
         "differentiates a rank-1 or rank-2 Tensor only"},
        /* The OPPOSITE direction of grad_body_index_bad_shape's rank
         * mismatch (a rank-2 base indexed with one subscript, vs. that
         * case's rank-1 base indexed with two) — the v1 op set's
         * elementwise-only fence restated on the other axis. */
        {"autograd_body_index_bad_shape", "must be a tracked rank-1 Tensor"},
        /* gitea #1896: the axis reductions and `mean()` have a VJP; what
         * stays refused is a rank-1 receiver, a non-literal axis and an axis
         * past 1. */
        {"autograd_body_sum_axis_rank1_refused",
         "must be a tracked rank-2 Tensor"},
        {"autograd_body_mean_axis_not_literal_refused",
         "takes the integer literal 0 or 1"},
        {"autograd_body_sum_axis_two_refused",
         "takes the integer literal 0 or 1"},
        {"autograd_body_gelu_tanh_refused",
         "must be initialized from a single named operation"},
        {"autograd_body_binds_float_with_mean",
         "may not bind a parameter or local named 'float'"},
        /* gitea #173 (DEC-TM-16): `len` is the SECOND free identifier a
         * synthesized sibling calls without minting it (after `range`,
         * gitea #113) -- a run-time extent is read as `len(w)`/`len(w[0])`,
         * and an item macro's renamer is textual, so the author's own `len`
         * binding would rename the emitted callee with it. Asked only where
         * a dynamic extent actually reaches the expansion; the ACCEPTED
         * twin at a fully literal shape is `autograd_literal_binds_len_ok`
         * (codegen.velo). */
        {"autograd_dynamic_binds_len",
         "may not bind a parameter or local named 'len'"},
        {"autograd_body_opaque_generic", "not curated by the 'ast' module"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            check_case_loaded(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* gitea #50 TM-S7 (DEC-TM-9): the synthesized `<name>_grad` sibling now
 * carries a real docstring (`TaskDecl.doc`), so an `@autograd` program
 * type-checks with NO diagnostics at all — before TM-S7 this same program
 * produced exactly one NOTE ("no docstring") for the synthesized sibling.
 * Asserting `diags.count == 0` (not merely "no NOTE mentions docstring")
 * catches the NOTE going away for the wrong reason too. */
void
test_meta_autograd_sibling_has_docstring(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        check_case_loaded("autograd_sibling_has_docstring", &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #204 (docs/tensor-macro-design.md section 17): `@tensor_opt`'s
 * three structural refusals -- a body-less `@extern`/`@native` task has
 * no statements to optimize, and a defaulted or `*args`/`**kwargs`
 * parameter cannot be REIFIED onto the sibling at all (`ast.velo`'s own
 * `Param` doc, gitea #204 post-ship review item 5). Every other shape is
 * a best-effort no-op (decline, not an error) this macro never refuses
 * (see stdlib/tensoropt.velo's own header), so this is the whole
 * refusal surface, not a sweep. */
void
test_meta_tensor_opt_refusals(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        check_case_loaded("tensor_opt_bodyless_refused", &diags, NULL),
        "tensor_opt_bodyless_refused");
    const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "has no body to optimize"), msg);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_t diags2;
    velo_lang_diag_list_init(&diags2);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        check_case_loaded("tensor_opt_defaulted_param_refused", &diags2, NULL),
        "tensor_opt_defaulted_param_refused");
    const char *msg2 = only_diag(&diags2, VELO_LANG_SEVERITY_ERROR)->msg;
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg2, "tensor_opt"), msg2);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg2, "'b'"), msg2);
    velo_lang_diag_list_destroy(&diags2);

    velo_lang_diag_list_t diags3;
    velo_lang_diag_list_init(&diags3);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE,
        check_case_loaded("tensor_opt_vararg_param_refused", &diags3, NULL),
        "tensor_opt_vararg_param_refused");
    const char *msg3 = only_diag(&diags3, VELO_LANG_SEVERITY_ERROR)->msg;
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg3, "tensor_opt"), msg3);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg3, "'args'"), msg3);
    velo_lang_diag_list_destroy(&diags3);
}

/* gitea #355: pin the bug itself, with a zero-transform ECHO item macro --
 * no CSE, no `@tensor_opt` logic at all, so any divergence is the macro
 * SYSTEM's doing. Each positive case must compile clean (zero diagnostics);
 * the actual "the sibling returns the same value as the original" proof
 * runs on both backends through tests/lang_cases/codegen/'s `macro_355_
 * echo_*`/`tensor_opt_*shadow*` pins (test_lang_codegen.c), since this
 * harness's `run_case` does not resolve the `from ast import *` these cases
 * need (see check_case_loaded's own doc). */
void
test_meta_355_param_reassign_sibling_reifies(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        check_case_loaded("macro_355_param_reassign_sibling_reifies", &diags,
                          NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

void
test_meta_355_const_shadow_before_let_sibling_reifies(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        check_case_loaded("macro_355_const_shadow_before_let_sibling_reifies",
                          &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

void
test_meta_355_self_init_shadow_sibling_reifies(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        check_case_loaded("macro_355_self_init_shadow_sibling_reifies", &diags,
                          NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

void
test_meta_355_ordinary_local_sibling_reifies(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        check_case_loaded("macro_355_ordinary_local_sibling_reifies", &diags,
                          NULL));
    TEST_ASSERT_EQUAL_size_t(0, diags.count);
    velo_lang_diag_list_destroy(&diags);
}

/* The free-reference check must NOT loosen into accepting everything: a
 * genuinely unbound name in a macro-built sibling (no param, no top-level
 * decl -- `macro_item_binder_is_outer_name`'s exemption does not apply) is
 * still refused, exactly as the hand-written original would be. */
void
test_meta_355_genuinely_unbound_name_still_refused(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        check_case_loaded("macro_355_genuinely_unbound_name_still_refused",
                          &diags, NULL));
    const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "unbound name"), msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "nonexistent_name"), msg);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #365: scoping a parameter over the item-macro free-reference walk
 * must not accept a GENUINE reference to a declaration invisible from the
 * decorated module -- still refused, same message as before. */
void
test_meta_365_genuine_invisible_free_reference_still_refused(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case_loaded(
            "macro_365_genuine_invisible_free_reference_still_refused", &diags,
            NULL));
    const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(msg, "item macro 'tensor_opt' produced a reference to "
                    "'block_to_source', which is not visible from the "
                    "decorated declaration's module"),
        msg);
    velo_lang_diag_list_destroy(&diags);
}

/* gitea #438: a template lambda's (never renamed) parameter must not capture
 * an argument spliced into a hole under it -- refused loudly, never a silent
 * rebinding of the caller's reference. */
void
test_meta_438_lambda_param_would_capture_spliced_argument_refused(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_case_loaded(
            "macro_438_lambda_param_would_capture_spliced_argument_refused",
            &diags, NULL));
    const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(msg, "macro 'capture_438' splices an argument that references "
                    "'z' inside a lambda whose own parameter 'z' would "
                    "capture it"),
        msg);
    velo_lang_diag_list_destroy(&diags);
}

/* THREE spellings of one set of scheduling bands, and this is what keeps them
 * from drifting apart:
 *
 *   1. the engine's BAND COUNT, VELO_CONFIG_PRIORITY_BANDS (velo/config.h) —
 *      the practical proxy for velo_task_priority_t, which a C test cannot
 *      enumerate. Adding a band to the C enum WITHOUT raising that constant
 *      slips past this, so raise them together;
 *   2. `@priority`'s accepted names (meta.c's table, whose VALUES are the
 *      engine's enum symbols, so only the NAMES could drift);
 *   3. the `TaskPriority` enum of the `velo.core` stdlib module, which a spawn
 * site and set_priority take — ordinary velo source, related to the other two
 *      by nothing but intent.
 *
 * Raise VELO_CONFIG_PRIORITY_BANDS, or add a band to one of them, and this
 * fails rather than leaving one spelling quietly short. The stdlib's members
 * are read out of the real module source, so this also proves the module still
 * parses and still declares the enum. */
void
test_meta_priority_names_match_the_engine(void)
{
    /* 1 vs 2: the meta layer's table covers every band the engine has, in the
     * engine's own order. */
    TEST_ASSERT_EQUAL_size_t((size_t)VELO_CONFIG_PRIORITY_BANDS,
                             velo_lang_meta_priority_band_count());
    for (size_t i = 0; i < velo_lang_meta_priority_band_count(); i++) {
        int band = -1;
        const char *name = velo_lang_meta_priority_band_name(i, &band);
        TEST_ASSERT_NOT_NULL(name);
        /* The i-th name is the band at ARRAY INDEX i — bands are SIGNED
         * (types.h), so the value is i - 4 (CRITICAL at 0 -> -4, DEFERRED
         * at 7 -> +3). */
        TEST_ASSERT_EQUAL_INT((int)i - 4, band);
    }

    /* 2 vs 3: the stdlib enum's members, in order, are those same names. */
    const char *src = velo_lang_stdlib_source("velo.core", 9);
    TEST_ASSERT_NOT_NULL_MESSAGE(src,
                                 "the `velo.core` stdlib module is missing");
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    const velo_ast_node_t *tp = NULL;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_ENUM_DECL && d->text_len == 12 &&
            memcmp(d->text, "TaskPriority", 12) == 0) {
            tp = d;
            break;
        }
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(tp, "`velo` declares no TaskPriority enum");
    TEST_ASSERT_EQUAL_size_t(velo_lang_meta_priority_band_count(),
                             tp->items.count);
    for (size_t i = 0; i < tp->items.count; i++) {
        const velo_ast_node_t *m = tp->items.items[i];
        int band = -1;
        const char *name = velo_lang_meta_priority_band_name(i, &band);
        TEST_ASSERT_EQUAL_size_t(strlen(name), (size_t)m->text_len);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, memcmp(m->text, name, m->text_len),
                                      name);
        /* …and the member's VALUE is the engine's band, since the compiler
         * hands it straight to velo_task_set_priority. */
        TEST_ASSERT_EQUAL_INT_MESSAGE(band, m->ival, name);
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `@derive[str]` on an enum — a STR ENUM: each member declares the text
 * `str(v)` renders, instead of `@derive[name]`'s identifier. Same synthesized
 * task, different literal, so the value stays the member's ordinal. */
void
test_meta_str_enum(void)
{
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          run_case("str_enum_renders_declared_text", &v));
    TEST_ASSERT_EQUAL_INT64(13, v.as.i); /* 5 + 7 + 1 */
}

/* What a str enum refuses. Each keeps one enum ONE thing: a member's string is
 * what str() renders, so a member without one has no answer, a string with no
 * decorator has no consumer, and two rendering targets would each claim the
 * same str(). */
void
test_meta_str_enum_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        {"str_enum_without_the_decorator", "add '@derive[str]'"},
        {"str_enum_member_without_a_string", "declares no string"},
        {"str_enum_with_both_targets", "both render str(v)"},
        /* `@unique` on a str enum constrains the STRINGS — its value meaning
         * cannot fire there, and an attribute that can never fire is worse
         * than an absent one. */
        {"str_enum_unique_same_text", "render the same text"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE, check_case(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* `@for f in @fields(T):` unrolls the body once per field at COMPILE TIME, `f`
 * bound to each field's name. `for_field_sum` sums a concrete struct's fields;
 * `for_generic` is THE flagship — a generic that unrolls per instantiation,
 * each clone folding its own iteration count and its own per-field `@if` arm,
 * with zero boxing (the C-backend parity case pins that). */
void
test_meta_for(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"for_field_sum", 42},
        {"for_generic", 42},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* `@derive[str]` synthesizes a `__str__`: a struct renders as `Name(f0, …)`
 * instead of the opaque `#Name`. `derive_str_basic` proves it ran (the string's
 * length); `derive_str_generic` proves it is monomorphized — each instantiation
 * gets its own renderer. The exact rendered text is pinned by the
 * codegen-parity cases (which capture stdout), not here. */
void
test_meta_derive_str(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"derive_str_basic", 11},   /* len("Point(3, 4)") */
        {"derive_str_generic", 13}, /* len("Box(7)") + len("Box(hi)") */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, run_case(cases[i].case_name, &v), cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* `@derive[eq]` synthesizes a structural `__eq__`, and the `__eq__` dunder
 * makes
 * `==` / `!=` dispatch to it (derived OR hand-written) instead of identity.
 * `derive_eq_nested` proves it recurses through struct fields;
 * `derive_eq_generic` that it monomorphizes; `eq_dunder_handwritten` that the
 * dispatch is not derive-specific; `derive_eq_none` that it is None-safe (a
 * recursive struct compares through its None terminator without faulting). */
void
test_meta_derive_eq(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"derive_eq_basic", 7},  {"derive_eq_generic", 3},
        {"derive_eq_nested", 3}, {"eq_dunder_handwritten", 3},
        {"derive_eq_none", 31}, /* None-safe: recursion, None field, None var */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                      run_case_loaded(cases[i].case_name, &v),
                                      cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* `@derive[iter]` synthesizes an `__iter__` that walks the object graph, and
 * the `__iter__` dunder makes `for x in obj` (and a comprehension) iterate it.
 * The two ORDERS are pinned by the visit sequence, digit by digit, so a walk
 * that visited the right nodes in the wrong order still fails.
 * `derive_iter_list_edge*` prove a `list[Self]` edge is traversed (and that its
 * children come out in declaration order, which is what the reversed push
 * order buys); `iter_dunder_handwritten` that the dispatch is not
 * derive-specific. */
void
test_meta_derive_iter(void)
{
    const struct {
        const char *case_name;
        int64_t want;
    } cases[] = {
        {"derive_iter_preorder", 4213},
        {"derive_iter_explicit_preorder", 4213},
        {"derive_iter_postorder", 1324},
        {"derive_iter_list_edge", 12453},
        {"derive_iter_list_edge_post", 45231},
        {"derive_iter_comprehension", 10},
        {"iter_dunder_handwritten", 7},
        /* 12 (the walk) + 100 (eq) + len("Node(5, None)") = 125. */
        {"derive_iter_with_str_and_eq", 125},
        /* GRAPH orders: a shared node is visited once, a cycle TERMINATES. */
        {"derive_iter_graph_dag", 192},
        {"derive_iter_graph_cycle", 123},
        {"derive_iter_graph_postorder_dag", 9120},
        {"derive_iter_graph_postorder_cycle", 321},
        {"derive_iter_graph_diamond", 1243},
        {"derive_iter_graph_list_edge", 1293},
        {"derive_iter_tree_optout", 4213},
        /* The ONLY case reaching the tree-postorder path (forward edge pushes
         * + the final reversal) since graph became the default. */
        {"derive_iter_tree_postorder", 1234},
        /* BFS: level order, its reverse, and dedup/termination. */
        {"derive_iter_bfs_level_order", 123456},
        {"derive_iter_bfs_tree", 123456},
        {"derive_iter_bfs_postorder", 654321},
        {"derive_iter_bfs_dag", 129},
        {"derive_iter_bfs_cycle", 1243},
        {"derive_iter_tree_bfs_postorder", 654321},
        /* @edges: the parent-pointer case, order control, and upward walks. */
        {"edges_excludes_parent", 2123},
        {"edges_order_is_the_listed_order", 132},
        {"edges_walks_upward", 321},
        {"derive_iter_bfs_list_edge", 12345},
        {"id_of_struct", 111},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_cell_t v = velo_lang_cell_none();
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                      run_case_loaded(cases[i].case_name, &v),
                                      cases[i].case_name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].want, v.as.i,
                                        cases[i].case_name);
    }
}

/* `@derive[str]` on a task is rejected by the meta layer's decorator pass (the
 * BACK pass over tasks), a position error — separate from the checker's
 * struct-synthesis pass, which never sees it. */
void
test_meta_derive_on_task(void)
{
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_case("derive_on_task", &diags, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "'@derive' cannot be used here: it belongs above the struct, enum or "
        "sum type it decorates",
        only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg);
    velo_lang_diag_list_destroy(&diags);
}

/* A non-`@` iterable is rejected by the PARSER (`@for` iterates a `@fields`,
 * and the parser knows that much before the checker runs) — a syntax error, not
 * the type error a wrong `@`-expression gets. */
void
test_meta_for_parse_rejects(void)
{
    velo_error_code_t rc = check_case("for_iter_not_at", NULL, NULL);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_EQUAL(VELO_ERROR_LANG_TYPE, rc);
}

/* `@abi[prefix="myns"]` is ACCEPTED, READABLE, and IDEMPOTENT.
 *
 * Three claims in one case because the third is the one nothing else would
 * catch. The checker is run TWICE over the SAME AST and must answer identically
 * — the meta layer folds and splices parts of the program (`@if` arms,
 * `@typename` literals), so an attribute pass that consumed or rewrote what it
 * read would pass once and behave differently the second time. Codegen re-runs
 * the checker on a program the VM may already have checked, so "twice over one
 * AST" is not a hypothetical ordering; it is `velo --emit-c` after a `velo` run
 * in the same process.
 *
 * It also pins that the checker READS the value rather than merely tolerating
 * it — an attribute that type-checks and reaches no consumer is exactly the
 * dead-attribute shape the loader refusal below exists to prevent. */
void
test_meta_abi_prefix_accepted(void)
{
    char *src = velo_case("meta", "abi_prefix_ok");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    for (int pass = 0; pass < 2; pass++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lang_typecheck_diags(prog, NULL, &diags, NULL, NULL));
        for (size_t i = 0; i < diags.count; i++) {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_LANG_SEVERITY_ERROR,
                                          diags.items[i].severity,
                                          diags.items[i].msg);
        }
        velo_lang_diag_list_destroy(&diags);

        uint32_t len = 0;
        const char *pfx = velo_lang_meta_abi_prefix(prog, &len);
        TEST_ASSERT_NOT_NULL(pfx);
        /* QUOTE-STRIPPED: the lexeme in the source is `"myns"`, and every
         * caller of the older kwarg readers had to strip the quotes by hand.
         * This one does it, so a consumer cannot forget and emit a C symbol
         * with a quote in it. */
        TEST_ASSERT_EQUAL_UINT32(4, len);
        TEST_ASSERT_EQUAL_INT(0, strncmp(pfx, "myns", len));
    }

    /* And a program with NO `@abi` reads back as "no prefix" rather than as
     * the default spelled a second time — the default belongs to the backend
     * (VELO_MANGLE_USER_PREFIX), and a second copy of it here is how the two
     * would drift. */
    char *plain = velo_case("meta", "deprecated_bare");
    TEST_ASSERT_NOT_NULL(plain);
    velo_token_list_t ptoks;
    velo_ast_node_t *pprog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(plain, strlen(plain), &ptoks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&ptoks, &pprog, NULL));
    uint32_t plen = 7;
    TEST_ASSERT_NULL(velo_lang_meta_abi_prefix(pprog, &plen));
    TEST_ASSERT_EQUAL_UINT32(0, plen);
    velo_ast_free(pprog);
    velo_token_list_destroy(&ptoks);
    free(plain);

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* Every way of getting `@abi` wrong is an ERROR that names WHICH rule it broke.
 *
 * The value rules are the interesting half: an attribute VALUE is a string
 * literal, so none of them is enforced by anything the author's identifiers
 * pass through. `velo`-leading would put user symbols in the runtime's C
 * namespace; `___` would mint names that re-parse as another mangling family's
 * (mangle.h's prefix-freeness); the rest would emit C that does not compile,
 * reported by the user's compiler against generated code. */
void
test_meta_abi_refusals(void)
{
    static const struct {
        const char *case_name;
        const char *needle;
    } cases[] = {
        {"abi_prefix_empty", "must not be empty"},
        {"abi_prefix_runtime_namespace", "the runtime's own C namespace"},
        /* The runtime rule is CASE-INSENSITIVE: the macro half of that
         * namespace is upper-case, and a rule that caught two of the sixteen
         * spellings would read as a typo check rather than a reservation. */
        {"abi_prefix_runtime_namespace_upper", "the runtime's own C namespace"},
        {"abi_prefix_holds_the_joint", "the compiler's minting joint"},
        {"abi_prefix_starts_with_a_digit", "must start with a letter"},
        /* A LEADING `_` is refused too, and not for parseability: `_` + the
         * appended separator is `__`, and `_X` at file scope is the other
         * half of C11 7.1.3's reservation — both are names the standard
         * gives to the implementation, exactly as `velo` is the runtime's. */
        {"abi_prefix_starts_with_an_underscore",
         "C reserves to the implementation"},
        {"abi_prefix_has_a_bad_character", "letters, digits and '_'"},
        {"abi_prefix_too_long", "at most 32 bytes"},
        /* A bare `@abi` configures nothing — refused rather than ignored. */
        {"abi_without_a_prefix", "requires prefix="},
        /* Keyword-only, and the hint names `@abi`'s OWN key. */
        {"abi_positional_argument", "e.g. prefix=\"...\""},
        {"abi_unknown_keyword", "has no keyword 'prefixx'"},
        {"abi_prefix_not_a_string", "takes a string literal"},
        /* ONE PER UNIT: a second copy would be silently dead, since everything
         * downstream reads the first. */
        {"abi_written_twice", "duplicate attribute '@abi'"},
        /* MODULE position only — and the hint must name a position the checker
         * then accepts, which is why `@abi` needed its own pos_hint arm. */
        {"abi_on_a_task", "above the module's docstring"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE, check_case(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        const char *msg = only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, cases[i].needle), msg);
        velo_lang_diag_list_destroy(&diags);
    }
}

/* A reflected `in` whose impure left operand does not fit `__contains__`'s
 * parameter is rejected at the operand with the parameter's own message,
 * through the loader (the prelude's helper is in scope), never in or by the
 * prelude helper `_contains_dispatch`. */
void
test_meta_reflected_in_mismatch(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_case_load(
        "meta", "reflected_in_mismatch_names_no_helper", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_cell_t v;
    rc = velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "argument 1 of '__contains__' expects List[float], "
                         "got List[int]"),
        diag.msg);
    TEST_ASSERT_NULL_MESSAGE(strstr(diag.msg, "dispatch"), diag.msg);
    /* `    print(rc_ints() in Rc(1))`: the operand's own position. */
    TEST_ASSERT_EQUAL_UINT32(11, diag.col);
    TEST_ASSERT_TRUE(diag.path == NULL || strstr(diag.path, "prelude") == NULL);
    velo_lang_loaded_free(&loaded);
}

/* Every way of misusing a compile-time expression is an ERROR that names the
 * fix. In particular an `@if` whose condition is merely a RUNTIME expression is
 * rejected — never silently demoted to a runtime `if`, because the contract of
 * `@if` is that the other arm does not exist. */
void
test_meta_expr_misuse(void)
{
    const struct {
        const char *case_name;
        const char *msg;
    } cases[] = {
        /* The message NAMES CATEGORIES rather than enumerating forms: the
         * enumeration hit VELO_LANG_EVAL_ERROR_MAX (156 of 160 with the
         * longest prefix), so `@is_function` could not be added without
         * truncating and two more foldable names are coming. The exhaustive
         * list lives in docs/lang/README.md's table, where it can be
         * complete. */
        {"meta_if_runtime_cond",
         "an '@if' condition must fold at compile time: a '@' form, a "
         "constant int comparison, a bool literal, or 'and'/'or'/'not'"},
        /* The function-type introspections (gitea issue #9 slice 1). Each
         * message is a position mistake or a domain one, and every new
         * diagnostic gets a row — the table is what keeps a reworded message
         * from silently becoming a worse one. */
        {"return_type_as_value",
         "'@return_type' is a type, not a value — it stands where a type does "
         "(an annotation, or an '@if' comparison)"},
        {"return_type_as_cond",
         "'@return_type' is a type, not a condition — compare it: "
         "'@return_type(T) == <type>'"},
        /* `@has_signature` (the guard `@is_function` could not be). Its
         * argument is a TYPE, so a runtime name is the argument mistake and a
         * type position is the position mistake. */
        {"has_signature_as_type",
         "'@has_signature' is a bool, not a type — it stands where a value "
         "does (an expression, or an '@if' condition)"},
        {"has_signature_arity",
         "'@has_signature' takes exactly 1 argument, but 0 were given"},
        {"has_signature_not_a_type", "unknown type 'x'"},
        {"is_function_as_type",
         "'@is_function' is a bool, not a type — it stands where a value does "
         "(an expression, or an '@if' condition)"},
        {"return_type_not_a_function",
         "'@return_type' needs a function type, got int"},
        /* `Func` is RESERVED-ONLY (gitea #621): the opaque function type
         * these two rows used to probe is unwritable, so they now pin the
         * reserved-name refusal at an `@` argument position. */
        {"return_type_opaque_func",
         "`Func` is reserved, not a type: name the function's signature, "
         "e.g. `(int) -> int`"},
        /* `@parameter_types` (slice 2) — a SEQUENCE, so its position mistake
         * is a different one: it stands only after `@for ... in`, never where
         * a type or a value does. */
        {"parameter_types_not_a_function",
         "'@parameter_types' requires a function type, got int"},
        /* An UNSPELLABLE parameter type — the arm's other error path, and the
         * reason the docs say "reaches every function type whose parameters
         * have an annotation spelling" rather than "total". It names WHICH
         * parameter, because with several the author cannot otherwise tell. */
        {"parameter_types_unspellable",
         "'@parameter_types' cannot name parameter 1's type — it has no "
         "spelling as an annotation"},
        {"parameter_types_opaque_func",
         "`Func` is reserved, not a type: name the function's signature, "
         "e.g. `(int) -> int`"},
        {"parameter_types_as_type",
         "'@parameter_types' is a sequence of types, not a type — it is "
         "iterated: '@for t in @parameter_types(T)'"},
        /* The same message from the VALUE and CONDITION positions, and both
         * rows earn their place: each position is a DIFFERENT folder, and the
         * value one must reject before it descends into the argument — with a
         * `@typeof(f)` inside (as written here) the first version reported
         * "'@typeof' is a type, not a value", blaming the one form in the
         * line that was used correctly. */
        {"parameter_types_as_value",
         "'@parameter_types' is a sequence of types, not a type — it is "
         "iterated: '@for t in @parameter_types(T)'"},
        {"parameter_types_as_cond",
         "'@parameter_types' is a sequence of types, not a type — it is "
         "iterated: '@for t in @parameter_types(T)'"},
        {"typeof_as_value",
         "'@typeof' is a type, not a value — it stands where a type does (an "
         "annotation, or an '@if' condition); for that type's NAME as a "
         "string, "
         "use '@typename'"},
        {"typename_as_type",
         "'@typename' is a string, not a type — a type is what '@typeof' "
         "yields"},
        {"typeof_alone",
         "'@typeof' cannot be used here: it belongs inside an expression or a "
         "type"},
        {"typeof_bracket",
         "'@typeof' is invoked by the compiler: write '@typeof(...)', with the "
         "parens that say so"},
        {"typeof_vs_non_type",
         "'@typeof' can only be compared with a type — a name like 'int' or "
         "'Point', a 'List[int]', or another '@typeof'"},
        {"has_field_as_type",
         "'@has_field' is a bool, not a type — it stands where a value does "
         "(an expression, or an '@if' condition)"},
        {"has_field_name_not_string",
         "'@has_field' takes the field name as a string literal"},
        {"has_field_not_a_type",
         "'@has_field' takes a type first — a name like 'Point', a "
         "'List[int]', or a '@typeof(x)'"},
        {"has_field_unknown_type", "unknown type 'Nope'"},
        {"has_field_arity",
         "'@has_field' takes 2 to 3 arguments, but 1 were given"},
        {"has_field_type_not_a_type",
         "'@has_field' matches a field type — a name like 'int' or 'Point', "
         "a 'List[int]', or a '@typeof(x)'"},
        {"typeof_as_cond",
         "'@typeof' is a type, not a condition — compare it: '@typeof(x) == "
         "<type>'"},
        {"typename_as_cond",
         "'@typename' is a string, not a compile-time condition — an '@if' "
         "condition folds a '@typeof' comparison or a '@has_field' / "
         "'@has_method'"},
        {"has_method_name_not_string",
         "'@has_method' takes the method name as a string literal"},
        {"has_method_sig_not_a_type",
         "'@has_method' matches a signature — a function type like "
         "'(int) -> int', or a '@typeof(task)'"},
        {"has_method_sig_not_func",
         "'@has_method' matches a signature: the third argument must be a "
         "function type, got int"},
        {"has_method_too_many_args",
         "'@has_method' takes 2 to 3 arguments, but 4 were given"},
        {"field_type_non_struct", "'@field_type' requires a struct, got int"},
        {"field_type_no_field", "P has no field 'z'"},
        {"field_type_as_value",
         "'@field_type' is a type, not a value — it stands where a type does "
         "(an annotation, or an '@if' comparison)"},
        {"field_type_as_cond",
         "'@field_type' is a type, not a condition — compare it: "
         "'@field_type(T, \"name\") == <type>'"},
        {"field_type_name_not_string",
         "'@field_type' takes the field name as a string literal"},
        /* A CALL, not `1 > 0`: that used to be this case's condition and it is
         * now FOLDED (slice 0 admits constant int comparisons), so the example
         * stopped demonstrating the rule while the rule itself still holds.
         * A call is runtime by construction and cannot drift the same way. */
        {"compile_assert_runtime_cond",
         "a '@compile_assert' condition must fold at compile time: a '@' form, "
         "a constant int comparison, a bool literal, or 'and'/'or'/'not'"},
        {"compile_assert_msg_not_string",
         "'@compile_assert' takes a condition and its message as a string "
         "literal"},
        {"compile_assert_in_expr",
         "'@compile_assert' cannot be used here: it belongs among the "
         "declarations, where it fires"},
        {"fields_in_value",
         "'@fields' is only valid as the iterable of an '@for' — write "
         "'@for f in @fields(T):'"},
        {"field_non_struct", "'@field' requires a struct, got int"},
        {"field_no_field", "P has no field 'z'"},
        {"field_name_not_string",
         "'@field' takes the field name as a string literal"},
        {"field_as_type",
         "'@field' is a value, not a type — it reads a struct field, so it "
         "stands where a value does (an expression); for that field's TYPE, "
         "use '@field_type'"},
        {"field_arity", "'@field' takes exactly 2 arguments, but 1 were given"},
        {"for_non_struct", "'@fields' requires a struct, got int"},
        {"for_iter_not_fields",
         "'@for' iterates a '@fields(T)' or a '@parameter_types(T)'"},
        {"derive_unknown_target",
         "'@derive' cannot derive 'nope' — the targets are: str, eq, hash, "
         "json, toml, csv, iter (with tree / graph, dfs / bfs and preorder / "
         "postorder)"},
        {"derive_string_arg",
         "'@derive' takes bare target names, like '@derive[str]' — not a "
         "string or other expression"},
        {"derive_non_strable",
         "'@derive[str]' on 'P': field 'a' of type Chan[int] cannot be "
         "rendered"},
        {"derive_action_form",
         "'@derive' is a decorator: write '@derive[...]', which attaches to "
         "the declaration below it"},
        {"derive_conflict",
         "'@derive[str]' on 'P': it already declares __str__ — remove one"},
        {"derive_no_args",
         "'@derive' takes 1 to 6 arguments, but 0 were given"},
        {"derive_eq_non_comparable",
         "'@derive[eq]' on 'P': field 'a' of type List[int] has no equality"},
        {"derive_eq_conflict",
         "'@derive[eq]' on 'P': it already declares __eq__ — remove one"},
        {"eq_wrong_arity", "__eq__ takes 'self' and one 'other' parameter"},
        {"eq_non_bool_return", "__eq__ must return bool"},
        {"derive_iter_conflict",
         "'@derive[iter]' on 'P': it already declares __iter__ — remove one"},
        {"derive_iter_no_edges",
         "'@derive[iter]' on 'P': it has no field of its own type — there is "
         "nothing to traverse (an edge is a 'P', a sum holding it, or a List "
         "of either)"},
        {"derive_order_without_iter",
         "'@derive' on 'P': a walk modifier "
         "('tree'/'graph'/'dfs'/'bfs'/'preorder'/'postorder') qualifies 'iter' "
         "— write '@derive[iter, postorder]'"},
        {"for_non_iterable_struct",
         "'for … in' requires a list, tuple, range, string, bytes, set, dict, "
         "or a "
         "struct with __iter__ ('@derive[iter]'), got P"},
        {"derive_iter_generic",
         "'@derive[iter]' on 'Cell': a generic struct cannot derive a "
         "traversal yet — its 'List[Cell[…]]' accumulator does not resolve to "
         "the monomorphized struct"},
        {"derive_iter_order_conflict",
         "'@derive[iter]' on 'P': 'preorder' and 'postorder' are opposite "
         "orders — pick one ('preorder' is the default)"},
        {"edges_unknown_field", "'@edges' on 'N': it has no field 'nope'"},
        {"edges_not_a_self_edge",
         "'@edges' on 'N': field 'v' is not a 'N', a sum holding it, or a "
         "List of either, so it cannot be an edge"},
        {"edges_named_twice", "'@edges' on 'N': 'left' is named twice"},
        {"edges_validated_without_derive",
         "'@edges' on 'P': it has no field 'typo'"},
        {"derive_iter_dfs_bfs_conflict",
         "'@derive[iter]' on 'P': 'dfs' and 'bfs' are opposite walks — pick "
         "one ('dfs' is the default)"},
        {"derive_iter_tree_graph_conflict",
         "'@derive[iter]' on 'P': 'tree' and 'graph' are opposite walks — "
         "pick one ('graph' is the default)"},
        {"id_of_non_struct", "id() cannot take int"},
        {"iter_wrong_arity", "__iter__ takes only 'self'"},
        {"iter_non_list_return", "__iter__ must return a list"},
        {"unique_wrong_position",
         "'@unique' cannot be used here: it belongs above the enum it "
         "decorates"},
        {"unique_args",
         "'@unique' takes exactly 0 arguments, but 1 were given"},
        {"unique_dup_value",
         "'@unique' enum 'E': member 'B' has the same value (1) as 'A'"},
        {"flags_negative_value",
         "'@flags' enum 'F': member 'A' has a negative value (-1) — a flag "
         "is a bit set"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_lang_diag_list_t diags;
        velo_lang_diag_list_init(&diags);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE, check_case(cases[i].case_name, &diags, NULL),
            cases[i].case_name);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(
            cases[i].msg, only_diag(&diags, VELO_LANG_SEVERITY_ERROR)->msg,
            cases[i].case_name);
        velo_lang_diag_list_destroy(&diags);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_meta_deprecated_call_warns);
    RUN_TEST(test_meta_deprecated_bare);
    RUN_TEST(test_meta_deprecated_unused_is_silent);
    RUN_TEST(test_meta_deprecated_warns_per_call);
    RUN_TEST(test_meta_no_warning_inside_deprecated);
    RUN_TEST(test_meta_deprecated_use_sites);
    RUN_TEST(test_meta_deprecated_in_default_arg);
    RUN_TEST(test_meta_deprecated_call_inside_macro_reports_call_site);
    RUN_TEST(test_meta_duplicate_attribute);
    RUN_TEST(test_meta_module_deprecated);
    RUN_TEST(test_meta_no_warning_inside_deprecated_module);
    RUN_TEST(test_meta_module_attribute_errors);
    RUN_TEST(test_meta_module_deprecated_marks_tasks);
    RUN_TEST(test_meta_module_does_not_clobber_task_tag);
    RUN_TEST(test_meta_deprecated_promoted);
    RUN_TEST(test_meta_malformed_attribute_is_an_error);
    RUN_TEST(test_meta_attribute_placement);
    RUN_TEST(test_meta_no_attributes);
    RUN_TEST(test_meta_deprecated_reaches_task_info);
    RUN_TEST(test_meta_compile_note);
    RUN_TEST(test_meta_compile_warning);
    RUN_TEST(test_meta_compile_error);
    RUN_TEST(test_meta_compile_error_precedes_the_check);
    RUN_TEST(test_meta_actions_fire_in_source_order);
    RUN_TEST(test_meta_wrong_form);
    RUN_TEST(test_meta_malformed_action);
    RUN_TEST(test_meta_extern_surface);
    RUN_TEST(test_meta_extern_runtime_declarations);
    RUN_TEST(test_meta_extern_runtime_recorded_values);
    RUN_TEST(test_meta_typeof_annotation);
    RUN_TEST(test_meta_typename_folds);
    RUN_TEST(test_meta_if_selects_an_arm);
    RUN_TEST(test_meta_if_dead_arm_is_not_checked);
    RUN_TEST(test_meta_if_no_arm_taken);
    RUN_TEST(test_meta_typeof_specialises_a_generic);
    RUN_TEST(test_meta_clone_reports_its_source_name);
    RUN_TEST(test_meta_if_survives_the_inference_pass);
    RUN_TEST(test_meta_if_in_every_block_context);
    RUN_TEST(test_meta_typeof_round_trips_every_type);
    RUN_TEST(test_meta_has_field);
    RUN_TEST(test_meta_has_field_specialises_a_generic);
    RUN_TEST(test_meta_has_method);
    RUN_TEST(test_meta_has_method_signature);
    RUN_TEST(test_meta_has_field_typed);
    RUN_TEST(test_meta_field_type);
    RUN_TEST(test_meta_field);
    RUN_TEST(test_meta_sizeof_folds);
    RUN_TEST(test_meta_sizeof_refusals);
    RUN_TEST(test_meta_bad_literal_points_at_the_literal);
    RUN_TEST(test_meta_align_raises_layout);
    RUN_TEST(test_meta_align_refusals);
    RUN_TEST(test_meta_str_enum);
    RUN_TEST(test_meta_str_enum_refusals);
    RUN_TEST(test_meta_priority_runs);
    RUN_TEST(test_meta_priority_refusals);
    RUN_TEST(test_meta_grad_refusals);
    RUN_TEST(test_meta_autograd_refusals);
    RUN_TEST(test_meta_autograd_sibling_has_docstring);
    RUN_TEST(test_meta_tensor_opt_refusals);
    RUN_TEST(test_meta_355_param_reassign_sibling_reifies);
    RUN_TEST(test_meta_355_const_shadow_before_let_sibling_reifies);
    RUN_TEST(test_meta_355_self_init_shadow_sibling_reifies);
    RUN_TEST(test_meta_355_ordinary_local_sibling_reifies);
    RUN_TEST(test_meta_355_genuinely_unbound_name_still_refused);
    RUN_TEST(test_meta_365_genuine_invisible_free_reference_still_refused);
    RUN_TEST(test_meta_438_lambda_param_would_capture_spliced_argument_refused);
    RUN_TEST(test_meta_priority_names_match_the_engine);
    RUN_TEST(test_meta_for);
    RUN_TEST(test_meta_for_parse_rejects);
    RUN_TEST(test_meta_derive_str);
    RUN_TEST(test_meta_derive_eq);
    RUN_TEST(test_meta_derive_iter);
    RUN_TEST(test_meta_derive_on_task);
    RUN_TEST(test_meta_compile_assert);
    RUN_TEST(test_meta_abi_prefix_accepted);
    RUN_TEST(test_meta_abi_refusals);
    RUN_TEST(test_meta_expr_misuse);
    RUN_TEST(test_meta_reflected_in_mismatch);
    return UNITY_END();
}
