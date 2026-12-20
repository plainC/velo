/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_os.c
 * @brief The `os` module on both backends (docs/os-api-design.md 7.1,
 *        tests/lang_cases/codegen/119_os_sessions.velo): `os.chdir` then a
 *        relative open or `fs` call in every block context, the session
 *        values, and `with Domain(session=s)`
 *        (tests/lang_cases/codegen/120_domain_session.velo).
 *
 * Every case prints what the relative call wrote, read back from OUTSIDE the
 * directory it chdir'd into, as an ABSOLUTE expectation: a relative path that
 * resolved against the process cwd instead fails the read.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* A chdir then a relative call in each block context, parking between the
 * two in the while, for and defer cases and in the spawned child. */
void
test_os_chdir_every_block_context(void)
{
    assert_codegen_loaded_pure_out("os_ctx_if", "velo_cg_os_if.d\n");
    assert_codegen_loaded_pure_out("os_ctx_while", "while\n");
    assert_codegen_loaded_pure_out("os_ctx_for", "012\n");
    assert_codegen_loaded_pure_out("os_ctx_method", "method\n");
    assert_codegen_loaded_pure_out("os_ctx_match", "match\n");
    assert_codegen_loaded_pure_out("os_ctx_select", "select1\n");
    assert_codegen_loaded_pure_out("os_ctx_error_match",
                                   "velo_cg_os_none.d 1403\n");
    assert_codegen_loaded_pure_out("os_ctx_defer", "velo_cg_os_defer.d\n");
    assert_codegen_loaded_pure_out("os_ctx_file_with", "file_with\n");
    assert_codegen_loaded_pure_out("os_ctx_domain", "domain sibling\n");
}

/* `with Domain(session=s)` (120_domain_session.velo) in every block context,
 * the binding inherited by a spawned child and its own child, put back on
 * every edge that leaves the block, and refused for a closed session. */
void
test_os_domain_session_every_block_context(void)
{
    assert_codegen_loaded_pure_out("dsess_ctx_if", "if\n");
    assert_codegen_loaded_pure_out("dsess_ctx_loops", "w0w1f0f1\n01\n");
    assert_codegen_loaded_pure_out("dsess_ctx_method", "method\n");
    assert_codegen_loaded_pure_out("dsess_ctx_match", "match 1403\n");
    assert_codegen_loaded_pure_out("dsess_ctx_select", "select1\n");
    assert_codegen_loaded_pure_out("dsess_ctx_defer_file_with",
                                   "deferred\nfile_with defer\n");
    assert_codegen_loaded_pure_out("dsess_inherit",
                                   "child grandchild\nsibling\n");
    assert_codegen_loaded_pure_out("dsess_nested",
                                   "outer again current\ninner\n");
    assert_codegen_loaded_pure_out("dsess_escapes", "012\n7left8\n");
    assert_codegen_loaded_pure_out("dsess_cancel_fault", "cancel\nout fault\n");
    /* `C:x` on Windows (DEC-OS-39), a relative name elsewhere. */
    assert_codegen_loaded_pure_out("dsess_drive_relative", "drive\n");
    assert_codegen_loaded_pure_out("dsess_in_file_with", "in\nout\n");
    /* A faulting session expression, in a program reaching no `os` native. */
    assert_codegen_loaded_pure_out("dsess_head_fault", "before\n");
    /* A fault at the open: `body` never prints under the default session. */
    assert_codegen_loaded_pure_out("dsess_closed", "before\n");
}

/* A close is idempotent, and a failed chdir or new_session answers the fs
 * code and moves nothing. */
void
test_os_session_values(void)
{
    assert_codegen_loaded_pure_out("os_sessions_values",
                                   "velo_cg_os_missing.d 1403\n"
                                   "velo_cg_os_missing.d 1403\n"
                                   "velo_cg_os_file.txt 1406\nTrue\n");
}

/* The environment table (125_os_environment.velo): unset vs empty, refused
 * names, environ() in name order, every block context. */
void
test_os_environment(void)
{
    assert_codegen_loaded_pure_out(
        "os_env_get_set_unset",
        "True\n\xc3\xa9t\xc3\xa9 \xc3\xa9t\xc3\xa9\nTrue True\n"
        "refused 0 3\nrefused 3 3\nrefused 3 3\nrefused value 3\n"
        "\xc3\xa9t\xc3\xa9 True False\nTrue False\n");
    assert_codegen_loaded_pure_out(
        "os_env_environ_in_name_order",
        "VELO_CG_A 1\nVELO_CG_B 2\nVELO_CG_C 3\n4\n");
    assert_codegen_loaded_pure_out("os_env_every_block_context",
                                   "pos0156 neg0156 none0156\nd True\n4\n3\n");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_os_chdir_every_block_context);
    RUN_TEST(test_os_session_values);
    RUN_TEST(test_os_domain_session_every_block_context);
    RUN_TEST(test_os_environment);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
