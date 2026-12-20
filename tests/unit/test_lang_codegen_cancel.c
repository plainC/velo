/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_cancel.c
 * @brief `d.cancel()`, the Domain's cancel, on both backends (gitea #1985;
 *        tests/lang_cases/codegen/172_domain_cancel.velo).
 *
 * The row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation: which `.cancel()` is the Domain's and
 * which is a value's own. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_domain_cancel_names(void)
{
    assert_codegen_out("domain_cancel_names",
                       "job 7\nend a\njob 1\njob 2\njob 3\nend inner\n"
                       "woke outer\nend outer\n");
}

/* A template local named like a Domain keeps the Domain's `d.cancel()`
 * reading as it does inline (gitea #2053). */
void
test_domain_cancel_macro_hygiene(void)
{
    assert_codegen_out("domain_cancel_macro_hygiene",
                       "end after\nend in\ndone\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_domain_cancel_names);
    RUN_TEST(test_domain_cancel_macro_hygiene);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
