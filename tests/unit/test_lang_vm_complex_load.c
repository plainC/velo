/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_vm_complex_load.c
 * @brief Where a runtime="complex" @extern's first call loads its library on
 *        the VM (gitea #1500): on the dedicated tier thread, never on the
 *        calling scheduler, whose slice a slow load (a cold LoadLibrary
 *        measured 74 ms on Windows) would push past the watchdog budget. A
 *        load that fails on the tier faults the CALLER with the load's own
 *        message once the job's future is ready.
 */

#include <stdint.h>
#include <string.h>

#include "velo/core/extern_tier.h" /* the tier count seam */
#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/types.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

#ifdef VELO_LANG_HAVE_FFI
/* Lex + parse @p src and run its `main` with a one-scheduler tier. */
static velo_error_code_t
run_with_tier(const char *src, velo_lang_cell_t *out,
              velo_lang_eval_diag_t *diag)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_extern_tier_set_count(1);
    velo_error_code_t rc = velo_lang_run_vm(prog, "main", out, NULL, diag);
    velo_extern_tier_set_count(0);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return rc;
}

/* THE PIN: the fixture library answers whether its caller is the thread that
 * loaded it. The complex call runs on the tier thread, so it answers 1 only
 * when the load ran there too. */
static void
test_complex_extern_loads_on_the_tier_thread(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"fixture.h\", "
                      "name=\"velo_fixture_loaded_here\", "
                      "lib=\"" VELO_TEST_LOAD_THREAD_LIB "\", "
                      "runtime=\"complex\"]\n"
                      "task loaded_here() -> i32\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return int(loaded_here())\n";
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t diag;
    memset(&diag, 0, sizeof(diag));
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, run_with_tier(src, &v, &diag),
                                  diag.msg);
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

/* A library the tier thread cannot load faults the caller with the load's
 * message, after the park. */
static void
test_complex_extern_load_failure_faults_the_caller(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"fixture.h\", name=\"f\", "
                      "lib=\"velo_no_such_library_1500.so\", "
                      "runtime=\"complex\"]\n"
                      "task f() -> i32\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return int(f())\n";
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t diag;
    memset(&diag, 0, sizeof(diag));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          run_with_tier(src, &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "cannot open library 'velo_no_such_library_1500.so'"),
        diag.msg);
}
#else
/* Say what did not run rather than report a silent OK. */
static void
test_complex_load_unavailable(void)
{
    TEST_IGNORE_MESSAGE("needs libffi");
}
#endif /* VELO_LANG_HAVE_FFI */

int
main(void)
{
    UNITY_BEGIN();
#ifdef VELO_LANG_HAVE_FFI
    RUN_TEST(test_complex_extern_loads_on_the_tier_thread);
    RUN_TEST(test_complex_extern_load_failure_faults_the_caller);
#else
    RUN_TEST(test_complex_load_unavailable);
#endif
    return UNITY_END();
}
