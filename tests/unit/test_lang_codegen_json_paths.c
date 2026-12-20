/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_json_paths.c
 * @brief json's path accessors (gitea #1126) and parse's nesting bound
 *        (gitea #1724): both backends answer the ABSOLUTE text below
 *        (tests/lang_cases/codegen/85_json_paths.velo spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Each answer get_str gives: the value, a wrong kind, a missing key, a
 * present null, an index in and out of range, a step through an array and
 * through a string, `$` itself, quoted keys and a zero-padded index; the
 * error's path is the failing step's. */
void
test_json_path_answers(void)
{
    assert_codegen_loaded_pure_out(
        "json_path_answers",
        "ok Ann\n"
        "err expected string, got number at $.user.age | $.user.age\n"
        "err missing key at $.user.email | $.user.email\n"
        "err expected string, got null at $.user[\"e-mail\"] | "
        "$.user[\"e-mail\"]\n"
        "ok b\n"
        "err index 5 out of range (length 2) at $.items[5] | $.items[5]\n"
        "err expected object, got array at $.items | $.items\n"
        "err expected object, got string at $.user.name | $.user.name\n"
        "err expected string, got object at $ | $\n"
        "ok dotted\n"
        "ok empty\n"
        "ok b\n");
}

/* Every typed getter found (propagated with `!`), then on the wrong kind. */
void
test_json_path_typed_getters(void)
{
    assert_codegen_loaded_pure_out("json_path_typed_getters",
                                   "42 1.5 True 3 k True\n"
                                   "expected number, got bool at $.ok\n"
                                   "expected bool, got null at $.none\n"
                                   "expected array, got object at $.meta\n"
                                   "expected object, got number at "
                                   "$.tags[0]\n");
}

/* A malformed path FAULTS at json's own fault site, with the path and why,
 * whatever the document holds; an index too large for an int is malformed. */
static void
assert_path_fault(const char *name, const char *msg)
{
    const char *src = velo_lang_stdlib_source("json", 4);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<json>",
                             "fault(f\"json: malformed path", "before\n", true,
                             msg);
}

void
test_json_path_malformed_faults(void)
{
    assert_path_fault(
        "json_path_malformed_no_dollar",
        "json: malformed path 'user.name' at byte offset 0: a path "
        "starts with '$'");
    assert_path_fault(
        "json_path_malformed_index",
        "json: malformed path '$[x]' at byte offset 2: an index is "
        "digits only");
    assert_path_fault("json_path_malformed_whatever_the_document",
                      "json: malformed path '$[\"a\"]x' at byte offset 6: a "
                      "step starts with '.' or '['");
    assert_path_fault("json_path_index_too_large",
                      "json: malformed path '$[18446744073709551615]' at byte "
                      "offset 2: an index is too large");
    assert_path_fault("json_path_index_int64_min",
                      "json: malformed path '$[9223372036854775808]' at byte "
                      "offset 2: an index is too large");
    assert_path_fault(
        "json_path_malformed_unclosed",
        "json: malformed path '$[\"a' at byte offset 1: an unclosed "
        "[\"key\"]");
}

/* parse refuses nesting past max_depth (default 512) with ONE JsonError at
 * the bracket that opens one too many, on both backends: at the exact
 * boundary, for arrays, objects and mixed, 200,000 deep (natively that was
 * `call depth exceeded`), raised and lowered; closed siblings do not count. */
void
test_json_depth_bound(void)
{
    assert_codegen_loaded_pure_out(
        "json_depth_bound",
        "arr 512 ok\n"
        "arr 513 err nested deeper than max_depth (512) at 512\n"
        "obj 512 ok\n"
        "obj 513 err nested deeper than max_depth (512) at 2560\n"
        "mix 512 ok\n"
        "mix 513 err nested deeper than max_depth (512) at 1536\n"
        "arr 200000 err nested deeper than max_depth (512) at 512\n"
        "obj 200000 err nested deeper than max_depth (512) at 2560\n"
        "raised 600 ok\n"
        "raised 601 err nested deeper than max_depth (600) at 600\n"
        "zero scalar ok\n"
        "zero empty err nested deeper than max_depth (0) at 1\n"
        "siblings ok\n"
        "inner err nested deeper than max_depth (4) at 17\n");
}

/* serialize bounds nesting like parse (default 512, `max_depth` keyword), at
 * the exact boundary for arrays and objects; parse refuses a negative
 * `max_depth` with one JsonError at 0. */
void
test_json_serialize_depth(void)
{
    assert_codegen_loaded_pure_out(
        "json_negative_depth",
        "err max_depth must not be negative (-1) at 0\n"
        "err max_depth must not be negative (-3) at 0\n");
    assert_codegen_loaded_pure_out("json_serialize_depth", "1025\n"
                                                           "3073\n"
                                                           "1201\n"
                                                           "19\n"
                                                           "1\n"
                                                           "{\"a\":[]}\n");
}

/* One container past the bound, and a negative bound, FAULT at json's own
 * fault sites with the same message on both backends. */
static void
assert_serialize_fault(const char *name, const char *needle, const char *msg)
{
    const char *src = velo_lang_stdlib_source("json", 4);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<json>", needle, "before\n", true,
                             msg);
}

void
test_json_serialize_depth_faults(void)
{
    assert_serialize_fault(
        "json_serialize_depth_fault", "fault(f\"json: serialize nested deeper",
        "json: serialize nested deeper than max_depth (512)");
    assert_serialize_fault("json_serialize_depth_fault_member",
                           "fault(f\"json: serialize nested deeper",
                           "json: serialize nested deeper than max_depth (3)");
    assert_serialize_fault("json_serialize_negative_depth_fault",
                           "fault(f\"json: max_depth must not be negative",
                           "json: max_depth must not be negative (-1)");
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
    RUN_TEST(test_json_path_answers);
    RUN_TEST(test_json_path_typed_getters);
    RUN_TEST(test_json_path_malformed_faults);
    RUN_TEST(test_json_depth_bound);
    RUN_TEST(test_json_serialize_depth);
    RUN_TEST(test_json_serialize_depth_faults);
#endif
    return UNITY_END();
}
