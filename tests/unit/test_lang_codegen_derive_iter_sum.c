/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_derive_iter_sum.c
 * @brief `@derive[iter]` over an edge whose type is a sum holding the struct,
 *        or a List of one (gitea #1779,
 *        tests/lang_cases/codegen/149_derive_iter_sum.velo): only the items
 *        that are the struct are walked, on both backends.
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation. One of the test_lang_codegen_* binaries:
 * the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every walk over a List[sum] edge; a single sum field; `@edges` naming one;
 * a second struct variant not walked into; a cycle that terminates. */
void
test_derive_iter_sum_edges(void)
{
    assert_codegen_out("derive_iter_sum_list_edge",
                       "[1, 2, 9, 3]\n[9, 2, 3, 1]\n[4, 2, 3, 1]\n"
                       "[1, 2, 3, 4]\n");
    assert_codegen_out("derive_iter_sum_field_edge", "[1, 2, 4, 3, 5]\n");
    assert_codegen_out("derive_iter_sum_edges_named", "[1, 3, 2]\n");
    assert_codegen_out("derive_iter_sum_other_struct_variant", "[1, 2, 3]\n");
    assert_codegen_out("derive_iter_sum_graph_cycle", "[1, 2, 3]\n[1, 2]\n");
}

/* `for el in doc` over xml.Element and html.Element: document order. */
void
test_derive_iter_xml_html(void)
{
    assert_codegen_loaded_pure_out("derive_iter_xml_html",
                                   "a b c d e\ndiv p span ul li li\n");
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
    RUN_TEST(test_derive_iter_sum_edges);
    RUN_TEST(test_derive_iter_xml_html);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
