/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file lang_typecheck_harness.c
 * @brief Shared helpers of the test_lang_typecheck_* binaries.
 */

#include "lang_typecheck_harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"

#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

/* Lex + parse + type-check a COMPLETE @p src (module docstring present); return
 * the checker's code (a parse error fails the test — the corpus is
 * well-formed).
 */
velo_error_code_t
tc_src(const char *src)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_error_code_t rc = velo_lang_typecheck(prog, NULL);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return rc;
}

/* Type-check @p src0, prepending the (mandatory) module docstring so the inline
 * corpus stays terse. */
velo_error_code_t
tc(const char *src0)
{
    char *src = malloc(strlen(src0) + 12);
    TEST_ASSERT_NOT_NULL(src);
    sprintf(src, "\"\"\"m\"\"\"\n%s", src0);
    velo_error_code_t rc = tc_src(src);
    free(src);
    return rc;
}

/* Type-check a case from tests/lang_cases/<group>.velo (complete source). */
velo_error_code_t
tc_case(const char *group, const char *name)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_error_code_t rc = tc_src(src);
    free(src);
    return rc;
}

/* Like @ref tc_case, but loads the case through the real multi-file loader, so
 * it may `from math import sqrt` — a direct parse resolves no imports. Checks
 * the MERGED program, which is what both backends are handed. */
velo_error_code_t
tc_case_loaded(const char *group, const char *name)
{
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load(group, name, &loaded, NULL);
    if (rc != VELO_SUCCESS) {
        return rc; /* a load/import failure, not a check result */
    }
    rc = velo_lang_typecheck(loaded.merged, NULL);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* Like @ref tc_case_loaded, but through velo_lang_typecheck_types, the
 * entry every backend runs. */
velo_error_code_t
tc_case_loaded_types(const char *group, const char *name)
{
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load(group, name, &loaded, NULL);
    if (rc != VELO_SUCCESS) {
        return rc; /* a load/import failure, not a check result */
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* Like @ref tc_case_types_msg (below), but loads through the real loader, so
 * it may `from ast import ...` -- macro system S3's procedural tier needs the
 * `ast` module resolved, which a bare velo_parse leaves as an unresolved
 * IMPORT node. Runs the RECORDING checker (velo_lang_typecheck_types) on the
 * MERGED program, exactly what both backends are handed. */
velo_error_code_t
tc_case_loaded_msg(const char *group, const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load(group, name, &loaded, NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* Like @ref tc_case_loaded_msg, but through velo_lang_typecheck_diags
 * instead of velo_lang_typecheck_types -- velo_lang_eval_diag_t carries no
 * source LINE, only a message, so a pin that must assert WHERE a diagnostic
 * landed (macro hardening MHF-S1: a macro's own `fail` must be reported at
 * the INVOCATION, docs/macro-hardening-design.md DEC-MHF-5 point 3) needs
 * the velo_lang_diag_list_t entry instead. @p diags is the caller's; a
 * rejection appends exactly one entry (the sticky error) to it. */
velo_error_code_t
tc_case_loaded_diags(const char *group, const char *name,
                     velo_lang_diag_list_t *diags)
{
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load(group, name, &loaded, NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    rc = velo_lang_typecheck_diags(loaded.merged, NULL, diags, NULL, NULL);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* Like @ref tc_case, but collects the check's warnings/notes into @p diags and
 * applies @p policy (both may be NULL). The caller frees @p diags. */
velo_error_code_t
tc_case_diags(const char *group, const char *name, velo_lang_diag_list_t *diags,
              const velo_lang_diag_policy_t *policy)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_error_code_t rc =
        velo_lang_typecheck_diags(prog, NULL, diags, policy, NULL);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* Like @ref tc_case, but runs the RECORDING checker (velo_lang_typecheck_types)
 * — the one every execution backend runs. Some rejections (the fully-static ANY
 * gate, the generic-struct single-instantiation + method-operator
 * re-validation) read recorded rtypes and so fire only in this mode. */
velo_error_code_t
tc_case_types(const char *group, const char *name)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc = velo_lang_typecheck_types(prog, NULL, &types);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* tc_case_types, also asserting that the error message contains @p want —
 * for a case where WHICH rule rejected matters, not just that one did (two
 * backstops behind the sharp check would otherwise mask its regression). */
velo_error_code_t
tc_case_types_msg(const char *group, const char *name, const char *want)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_typecheck_types(prog, &diag, &types);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* tc_case_types_msg, additionally asserting the message does NOT contain
 * @p forbid — the DISCRIMINATION form, for a diagnostic whose value is partly
 * in what it declines to say.
 *
 * A hint that fires everywhere pins nothing: the positive row passes under an
 * unconditional hint just as happily as under a correct one, so the ABSENCE
 * rows are what actually hold the rule. Contains-and-not-contains in ONE call
 * keeps both halves on the same message — asserting them separately would let
 * a future edit satisfy each from a different diagnostic. */
velo_error_code_t
tc_case_types_msg_without(const char *group, const char *name, const char *want,
                          const char *forbid)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_typecheck_types(prog, &diag, &types);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    TEST_ASSERT_NULL_MESSAGE(strstr(diag.msg, forbid), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* Type-check @p src verbatim (no module docstring prepended) — for testing the
 * module-docstring rule itself. */
velo_error_code_t
tc_raw(const char *src)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_error_code_t rc = velo_lang_typecheck(prog, NULL);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return rc;
}

/* Like @ref tc, but runs the RECORDING checker (velo_lang_typecheck_types) —
 * the one every execution backend runs. The fully-static ANY gate (a value with
 * no inferrable static type is a hard error) fires only in this mode, so the
 * gate's rejections must be asserted here, not through the loose @ref tc. */
velo_error_code_t
tc_strict(const char *src0)
{
    char *src = malloc(strlen(src0) + 12);
    TEST_ASSERT_NOT_NULL(src);
    sprintf(src, "\"\"\"m\"\"\"\n%s", src0);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc = velo_lang_typecheck_types(prog, NULL, &types);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

/* CHECKING ONE AST TWICE MUST GIVE THE SAME ANSWER (gitea #44 slice 2).
 *
 * The check's entry points are self-sufficient by contract, so one AST really
 * is checked twice — the VM-oracle-then-codegen path does exactly that. A
 * refinement pattern's predicate is SPLICED onto its arm's guard, which makes
 * the check a MUTATING pass, and any rule that reads what the splice writes
 * will answer differently the second time.
 *
 * That is not hypothetical: the fallible-match coverage rule tested
 * `arm->b == NULL`, so a program with a refinement pattern in an error arm was
 * ACCEPTED on the first check and rejected on the second with "'TooBig' has no
 * arm" — about an arm plainly present in the source. Worse, a corpus case that
 * checks once is structurally blind to it, which is why this pin runs the
 * check itself twice rather than asserting a result.
 *
 * @p name is a case whose answer must not drift, whether it is accepted or
 * rejected. */
void
assert_check_is_idempotent(const char *group, const char *name)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_error_code_t first = VELO_SUCCESS;
    char first_msg[sizeof(((velo_lang_eval_diag_t *)0)->msg)] = {0};
    for (int i = 0; i < 3; i++) {
        velo_lang_typeinfo_t *types = NULL;
        velo_lang_eval_diag_t diag = {0};
        velo_error_code_t rc = velo_lang_typecheck_types(prog, &diag, &types);
        velo_lang_typeinfo_free(types);
        if (i == 0) {
            first = rc;
            memcpy(first_msg, diag.msg, sizeof first_msg);
        } else {
            TEST_ASSERT_EQUAL_INT_MESSAGE(first, rc, name);
            /* AND THE MESSAGE. A code-only comparison cannot see a pass whose
             * SECOND run reports something else for the same program, which is
             * exactly the shape of a splice that runs twice: the program still
             * fails, so the code matches, while the diagnostic the user would
             * read has been replaced. MEASURED — with the derived-field
             * expansion's own idempotency mark removed, every ^test_ target
             * stayed green and only this comparison moves. */
            TEST_ASSERT_EQUAL_STRING_MESSAGE(first_msg, diag.msg, name);
        }
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* gitea #154 S0 (DEC-DC-1 (a)): load @p name through the real loader (a TLS
 * case imports `tls`), run the RECORDING checker (the rule's mode) and return
 * its code; a rejection must carry @p want and land on line @p line of the
 * case — the wait itself, or the CALL in the defer body that starts a
 * transitive chain. */
velo_error_code_t
tc_defer_wait_case(const char *name, const char *want, int line)
{
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load("typecheck", name, &loaded, NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    if (want != NULL) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
        TEST_ASSERT_EQUAL_INT_MESSAGE(line, diag.line, name);
    } else {
        TEST_ASSERT_EQUAL_STRING_MESSAGE("", diag.msg, name);
    }
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return rc;
}
