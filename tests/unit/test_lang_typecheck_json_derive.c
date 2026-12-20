/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_json_derive.c
 * @brief `@derive[json]` and its call sites (gitea #1126): each compile
 *        error, by message (tests/lang_cases/typecheck/json_derive.velo).
 *        The decoding itself is pinned on both backends by
 *        test_lang_codegen_json_derive.c. Shared helpers:
 *        lang_typecheck_harness.c.
 */

#include "velo/types.h"

#include "lang_typecheck_harness.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void
rejects(const char *name, const char *want)
{
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, tc_case_loaded_msg("typecheck", name, want), name);
}

/* The derive's own refusals, each at the struct or the field. */
void
test_json_derive_refusals(void)
{
    rejects("json_derive_needs_import",
            "'@derive[json]' on 'A' needs 'import json' in its module");
    rejects("json_derive_field_no_form",
            "'@derive[json]' on 'A': field 'x' of type Set[int] has no JSON "
            "form (int, float, bool, str, List[T], Dict[str, T] or a "
            "@derive[json]");
    rejects("json_derive_field_struct_underived",
            "field 'xs' of type B has no JSON form (add @derive[json] to that "
            "type)");
    rejects("json_derive_dict_key_not_str",
            "field 'm' of type Dict[int, int] has no JSON form");
    rejects("json_derive_has_to_json",
            "'@derive[json]' on 'A': it already declares to_json — remove "
            "one");
    rejects("json_derive_reserved_name",
            "'@derive[json]' on 'djes': a type name starting with 'dj' "
            "would collide with the derived code's locals");
    rejects("json_derive_generic",
            "'@derive[json]' on generic struct 'Box' is not supported");
}

/* The call sites name the call, not json's or the minted code. */
void
test_json_derive_call_sites(void)
{
    rejects("json_decode_underived",
            "'json.decode[T]' needs a @derive[json] type: 'B' has no "
            "'@derive[json]'");
    rejects("json_decode_not_a_type",
            "'json.decode[T]' needs a @derive[json] type for T");
    rejects("json_from_json_underived",
            "'from_json' needs a @derive[json] type: 'B' has no "
            "'@derive[json]'");
    rejects("json_encode_underived",
            "'json.encode' needs a value of a @derive[json] type, got int");
    rejects("json_encode_wrong_t",
            "'json.encode' needs a value of a @derive[json] type A, got C");
}

/* The enum and sum type refusals, and the decorator on a `type` declaration
 * that is not a sum. */
void
test_json_derive_enum_sum_refusals(void)
{
    rejects("json_derive_flags_enum",
            "'@derive[json]' on '@flags' enum 'Perm' is not supported: a "
            "combination of flags has no member name to write");
    rejects("json_derive_enum_field_underived",
            "field 'c' of type Color has no JSON form (add @derive[json] to "
            "that type)");
    rejects("json_derive_sum_variant_underived",
            "'@derive[json]' on sum type 'S': variant 'B' has no JSON form "
            "(add @derive[json] to it)");
    rejects("json_derive_sum_bad_target",
            "'@derive' on a sum type cannot derive 'eq' — the sum type "
            "targets are: json, toml");
    rejects("json_derive_sum_bad_attr",
            "'@unique' cannot be used here: it belongs above the enum it "
            "decorates");
    rejects("json_derive_refinement_decorated",
            "'@derive' cannot decorate refinement type 'Pos': only a sum type "
            "(`type S = A | B`) takes a decorator");
    rejects("json_sum_to_json_args", "'to_json' takes no arguments, got 1");
    rejects("json_alias_shadows",
            "'@derive[json]' on 'A': the import alias 'path' shadows a name "
            "the derived code uses; pick another alias");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "json_alias_file_ok"));
}

/* Only a derived body reaches json's support tasks. */
void
test_json_support_stays_private(void)
{
    rejects("json_private_support_stays_private",
            "'_dj_absent' is private to module 'json'");
}

/* A generic struct's derived __hash__ is built per use (gitea #1836). */
void
test_derive_hash_generic_per_use(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "derive_hash_generic_names_field",
                          "a struct dict key ('Box[List[int]]') cannot derive "
                          "__hash__: field 'v' of type List[int] is not "
                          "hashable"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "derive_hash_generic_unhashed_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "derive_hash_generic_two_params_float",
                          "a struct set element ('Pair[int, float]') cannot "
                          "derive __hash__: field 'b' of type float"));
    assert_check_is_idempotent("typecheck", "derive_hash_generic_names_field");
    assert_check_is_idempotent("typecheck", "derive_hash_generic_unhashed_ok");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_json_derive_refusals);
    RUN_TEST(test_json_derive_call_sites);
    RUN_TEST(test_json_derive_enum_sum_refusals);
    RUN_TEST(test_json_support_stays_private);
    RUN_TEST(test_derive_hash_generic_per_use);
    return UNITY_END();
}
