/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_facts.c
 * @brief `@facts[...]` contracts (docs/testing-dream.md T16): the values the
 * checker refuses, each fact a contract names compared with the pass that
 * decides it (velo_lang_facts_check), and the plain check ignoring them.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/facts.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stddef.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/facts.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */

#include "lang_typecheck_harness.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Case @p name checks clean; its contracts fail @p want_failed times, the
 * first message holding @p want (NULL: none). */
static void
assert_contracts(const char *name, size_t want_failed, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("typecheck", name, &loaded, NULL), name);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    size_t failed = velo_lang_facts_check(loaded.merged, name, &diags);
    velo_lang_typeinfo_free(types);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(want_failed, failed, name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(want_failed, diags.count, name);
    if (want != NULL) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diags.items[0].msg, want),
                                     diags.items[0].msg);
        TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR,
                              diags.items[0].severity);
    }
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

void
test_facts_that_hold(void)
{
    assert_contracts("facts_hold", 0, NULL);
    assert_contracts("facts_fails_hold", 0, NULL);
}

void
test_facts_that_fail(void)
{
    assert_contracts("facts_parks_fail", 1,
                     "@facts[parks=0] does not hold for 'napper': it parks 1 "
                     "time: 6:5 sleep");
    assert_contracts("facts_uses_fail", 1,
                     "@facts[uses=none] does not hold for 'lister': it "
                     "reaches fs");
    assert_contracts("facts_temp_uses_fail", 1,
                     "@facts[uses=fs] does not hold for 'scratch': it "
                     "reaches entropy, env");
    assert_contracts("facts_method_uses_fail", 1,
                     "@facts[uses=none] does not hold for 'Clock.wait': it "
                     "reaches clock");
    assert_contracts("facts_rewinds_fail", 1,
                     "@facts[rewinds=True] does not hold for 'sum': the loop "
                     "at 7 keeps its memory: the scope mints a channel or a "
                     "closure (mints-handle at 8)");
    assert_contracts("facts_native_fail", 1,
                     "@facts[native=True] does not hold for 'lister': the C "
                     "backend declines it");
    assert_contracts("facts_native_undecided", 2,
                     "@facts[native=True] does not hold for 'one': not "
                     "decided: the program declined elsewhere, at 'lister'");
    assert_contracts("facts_rewinds_false_holds", 0, NULL);
    assert_contracts("facts_rewinds_false_fail", 1,
                     "@facts[rewinds=False] does not hold for 'find': every "
                     "loop scope of it gets its rewind");
    assert_contracts("facts_generic_clones", 2,
                     "@facts[parks=0] does not hold for 'wait[");
    assert_contracts("facts_uses_unproved", 1,
                     "@facts[uses=none] does not hold for 'top': cannot be "
                     "proved: the walk does not follow the call at");
    assert_contracts("facts_native_false_fail", 1,
                     "@facts[native=False] does not hold for 'one': the C "
                     "backend lowers it");
    assert_contracts("facts_native_false_holds", 0, NULL);
    assert_contracts("facts_fails_fail", 2,
                     "@facts[fails=Short] does not hold for 'two': it can "
                     "fail with Long");
    /* The depth cap records a decline for f31 and the program still lowers:
     * the program's verdict decides, as `--facts` says. */
    assert_contracts("facts_native_false_depth_cap", 1,
                     "@facts[native=False] does not hold for 'f31': the C "
                     "backend lowers it");
}

/* A unit with no main: `native=` has no whole-program verdict, so a note
 * says it is not checked, and the other facts still are. */
void
test_facts_library_native_noted(void)
{
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load("typecheck", "facts_library_native", &loaded, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types));
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    size_t failed = velo_lang_facts_check(loaded.merged, "lib", &diags);
    velo_lang_typeinfo_free(types);
    TEST_ASSERT_EQUAL_size_t(0, failed);
    TEST_ASSERT_EQUAL_size_t(3, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    TEST_ASSERT_EQUAL_STRING("@facts[native=...] is not checked for 'add': a "
                             "unit with no main has no whole-program verdict",
                             diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(
        "@facts[uses=...] of 'add' is judged as this module alone: an "
        "importer may hand it satisfiers and task values this module does "
        "not have",
        diags.items[1].msg);
    TEST_ASSERT_EQUAL_STRING(
        "@facts[rewinds=...] of 'add' is judged as this module alone: a task "
        "another module calls is no region root in the importing program",
        diags.items[2].msg);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

void
test_facts_values_refused(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"facts_no_fact_rejected",
         "'@facts' names no fact: give parks=, native=, rewinds=, uses= or "
         "fails="},
        {"facts_fails_none_in_list_rejected",
         "'@facts[fails=...]': 'none' stands alone, not in a list"},
        {"facts_unknown_class_rejected",
         "'@facts[uses=...]': no capability class 'gpu' (one of none, fs, "
         "net, proc, clock, entropy, env, extern)"},
        {"facts_none_in_list_rejected",
         "'@facts[uses=...]': 'none' stands alone, not in a list"},
        {"facts_string_uses_rejected",
         "'@facts[uses=...]' takes a name or a list of names"},
        {"facts_bodyless_rejected",
         "'@facts' cannot apply to the body-less task 'c_abs': its "
         "implementation is C"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_loaded_msg("typecheck", rows[i].name, rows[i].want),
            rows[i].name);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_facts_that_hold);
    RUN_TEST(test_facts_that_fail);
    RUN_TEST(test_facts_library_native_noted);
    RUN_TEST(test_facts_values_refused);
    return UNITY_END();
}
