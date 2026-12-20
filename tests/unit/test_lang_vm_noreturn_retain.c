/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_vm_noreturn_retain.c
 * @brief velo_lang_run_vm's teardown decision under a live noreturn extern
 *        job (gitea #519): a run that dispatched a runtime="noreturn"
 *        @extern RETAINS its compiled program (the job on the leaked tier
 *        thread still reads the program-owned extern descriptor), and a
 *        run that did not frees it as before.
 *
 * Its OWN binary: the noreturn case leaves a dedicated thread parked in
 * pause(2) forever and the global shutdown request set (extern_tier.c's
 * noreturn posture), so no later case in the same process could boot an
 * engine — the noreturn case runs LAST. Before the fix TSan reported the
 * free racing the tier thread's read (row lang_extern_noreturn_mainloop);
 * this pin is the deterministic half — the decision itself — that fails
 * in an ordinary build when the retention is neutered.
 */

#include <stdint.h>
#include <string.h>

#include "velo/core/extern_tier.h" /* the tier count seam */
#include "velo/extern_pool.h"      /* velo_extern_pool_noreturn_claims */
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
run_with_tier(const char *src, velo_lang_cell_t *out)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_extern_tier_set_count(1);
    velo_error_code_t rc = velo_lang_run_vm(prog, "main", out, NULL, NULL);
    velo_extern_tier_set_count(0);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return rc;
}

/* The negative arm: a COMPLEX extern returns and releases its scheduler,
 * so nothing outlives the run and the program is freed (not retained). */
static void
test_complex_extern_run_frees_program(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"<math.h>\", name=\"sin\", lib=\"m\", "
                      "runtime=\"complex\"]\n"
                      "task slow_sin(x: f64) -> f64\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    v: float = float(slow_sin(0.0))\n"
                      "    if v == 0.0:\n"
                      "        return 42\n"
                      "    return 1\n";
    uint32_t claims = velo_extern_pool_noreturn_claims();
    uint32_t retained = velo_lang_vm_retained_program_count();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_with_tier(src, &v));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    TEST_ASSERT_EQUAL_UINT32(claims, velo_extern_pool_noreturn_claims());
    TEST_ASSERT_EQUAL_UINT32(retained, velo_lang_vm_retained_program_count());
}

#if !defined(_WIN32)
/* THE PIN: pause(2) never returns, so its job still holds the descriptor
 * after the run — the program must be retained, not freed. */
static void
test_noreturn_extern_run_retains_program(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"<unistd.h>\", name=\"pause\", "
                      "lib=\"c\", runtime=\"noreturn\"]\n"
                      "task mainloop() -> None\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mainloop()\n"
                      "    return 7\n";
    uint32_t claims = velo_extern_pool_noreturn_claims();
    uint32_t retained = velo_lang_vm_retained_program_count();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, run_with_tier(src, &v));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_UINT32(claims + 1u, velo_extern_pool_noreturn_claims());
    TEST_ASSERT_EQUAL_UINT32(retained + 1u,
                             velo_lang_vm_retained_program_count());
}
#endif /* !_WIN32 */
#endif /* VELO_LANG_HAVE_FFI */

#if !defined(VELO_LANG_HAVE_FFI) || defined(_WIN32)
/* Say what did not run rather than report a silent OK. */
static void
test_noreturn_retention_unavailable(void)
{
    TEST_IGNORE_MESSAGE("needs libffi and POSIX pause(2)");
}
#endif

int
main(void)
{
    UNITY_BEGIN();
#ifdef VELO_LANG_HAVE_FFI
    RUN_TEST(test_complex_extern_run_frees_program);
#if !defined(_WIN32)
    RUN_TEST(test_noreturn_extern_run_retains_program); /* LAST: see @file */
#endif
#endif
#if !defined(VELO_LANG_HAVE_FFI) || defined(_WIN32)
    RUN_TEST(test_noreturn_retention_unavailable);
#endif
    return UNITY_END();
}
