/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_comment_text.c
 * @brief Source text copied into a C comment stays in it (gitea #2140,
 *        tests/lang_cases/codegen/186_comment_text.velo).
 *
 * A `#` comment and a docstring are written into the emitted C as comments;
 * a line splice before a lone carriage return closed one and compiled the
 * rest of the line natively, while the VM ran nothing. The row compiles the
 * case with the parity flags (-std=c11: trigraphs on), runs it and compares
 * it to the VM, and its stdout is an absolute expectation. One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The case's text with each `<CR>` written as a carriage return. */
static char *
case_with_cr(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL(src);
    char *w = src;
    for (const char *r = src; *r != '\0';) {
        if (strncmp(r, "<CR>", 4) == 0) {
            *w++ = '\r';
            r += 4;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
    return src;
}

void
test_comment_splice_injection(void)
{
    char *src = case_with_cr("comment_splice_injection");
    TEST_ASSERT_NOT_NULL(strchr(src, '\r'));
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load_src(src, "comment_splice_injection", &loaded, &diag),
        diag.msg);
    free(src);
    /* No carriage return and no trigraph reach the emitted C. */
    enum { CAP = 1 << 20 };
    char *c = malloc(CAP);
    TEST_ASSERT_NOT_NULL(c);
    emit_c_text(loaded.merged, c, CAP);
    TEST_ASSERT_NULL(strchr(c, '\r'));
    TEST_ASSERT_NULL(strstr(c, "?"
                               "?/")); /* split: no trigraph here */
    free(c);
    /* And the program prints only what main prints, on both backends. */
    g_cg_expect_out = "1\n";
    assert_codegen_prog(loaded.merged, "comment_splice_injection");
    velo_lang_loaded_free(&loaded);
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
    RUN_TEST(test_comment_splice_injection);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
