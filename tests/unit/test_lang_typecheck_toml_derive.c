/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_toml_derive.c
 * @brief `@derive[toml]` and its call sites (docs/settings-design.md T2):
 *        each compile error, by message
 *        (tests/lang_cases/typecheck/toml_derive.velo). The decoding itself
 *        is pinned on both backends by test_lang_codegen_toml.c. Shared
 *        helpers: lang_typecheck_harness.c.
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

/* The derive's own refusals, each at the type or the field. */
void
test_toml_derive_refusals(void)
{
    rejects("toml_derive_needs_import",
            "'@derive[toml]' on 'A' needs 'import toml' in its module");
    rejects("toml_derive_field_no_form",
            "'@derive[toml]' on 'A': field 'x' of type Set[int] has no TOML "
            "form (a scalar, a datetime type, List[T], Dict[str, T] or a "
            "@derive[toml] type)");
    rejects("toml_derive_field_struct_underived",
            "field 'xs' of type B has no TOML form (add @derive[toml] to that "
            "type)");
    rejects("toml_derive_dict_key_not_str",
            "field 'm' of type Dict[int, int] has no TOML form");
    rejects("toml_derive_has_from_toml",
            "'@derive[toml]' on 'A': it already declares from_toml — remove "
            "one");
    rejects("toml_derive_has_to_toml",
            "'@derive[toml]' on 'A': it already declares to_toml — remove "
            "one");
    rejects("toml_derive_enum_has_to_toml",
            "'@derive[toml]' on 'Mode': it already declares to_toml — remove "
            "one");
    rejects("toml_derive_generic",
            "'@derive[toml]' on generic struct 'Box' is not supported");
    rejects("toml_derive_flags_enum",
            "'@derive[toml]' on '@flags' enum 'Perm' is not supported: a "
            "combination of flags has no member name to read");
    rejects("toml_derive_sum_variant_underived",
            "'@derive[toml]' on sum type 'S': variant 'B' has no TOML form "
            "(add @derive[toml] to it)");
}

/* The derived code's own namespaces: its locals' prefix and the template's
 * two placeholder prefixes (typecheck_derive_tpl.h). */
void
test_toml_derive_reserved_names(void)
{
    rejects("toml_derive_reserved_name",
            "'@derive[toml]' on 'tqt': a type name starting with 'tq' would "
            "collide with the derived code's locals");
    rejects("toml_derive_placeholder_name",
            "'@derive[toml]' on 'djPH0': a type name starting with 'djPH' "
            "would collide with the derived code's placeholders");
    rejects("toml_derive_expr_placeholder_name",
            "'@derive[toml]' on 'djEX0': a type name starting with 'djEX' "
            "would collide with the derived code's placeholders");
}

/* An absent struct-typed field decodes an empty table, so a struct that
 * reaches itself that way is refused; a default or `| None` breaks the
 * chain. */
void
test_toml_derive_self_reach(void)
{
    rejects("toml_derive_self_reach",
            "'@derive[toml]' on 'B': field 'a' reaches 'B' again, so an "
            "absent table would never end; add a default or `| None`");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "toml_derive_self_reach_ok"));
    /* A cycle beside the struct being derived ends that struct's walk and
     * is refused at its own struct; 32 levels of two fields each are 2^31
     * paths but 32 structs, each visited once. */
    rejects("toml_derive_cycle_beside",
            "'@derive[toml]' on 'B': field 'x' reaches 'B' again");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case_loaded("typecheck", "toml_derive_wide_dag"));
    /* 80 defaulted fields: a minted task and a cloned default each, past any
     * fixed placeholder table. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "toml_derive_many_defaults"));
}

/* The call sites name the call, not toml's or the minted code. */
void
test_toml_derive_call_sites(void)
{
    rejects("toml_decode_underived",
            "'toml.decode[T]' needs a @derive[toml] type: 'B' has no "
            "'@derive[toml]'");
    rejects("toml_load_not_a_type",
            "'toml.load[T]' needs a @derive[toml] type for T");
    rejects("toml_from_toml_underived",
            "'from_toml' needs a @derive[toml] type: 'B' has no "
            "'@derive[toml]'");
    rejects("toml_encode_enum",
            "'toml.encode' needs a value of a @derive[toml] struct or sum "
            "type (a document is a table), got Mode");
    rejects("toml_encode_underived",
            "'toml.encode' needs a value of a @derive[toml] struct or sum "
            "type (a document is a table), got B");
    rejects("toml_encode_index_enum",
            "'toml.encode[T]' needs a @derive[toml] struct or sum type for "
            "T");
    rejects("toml_encode_arity",
            "'toml.encode' takes exactly one argument, got 2");
    rejects("toml_encode_not_the_named_sum",
            "'toml.encode' needs a value of a @derive[toml] struct or sum "
            "type S (a document is a table), got C");
    rejects("toml_update_enum",
            "'toml.update[T]' needs a @derive[toml] struct or sum type for T "
            "(a document is a table), got enum 'Mode'");
    rejects("toml_update_underived",
            "'toml.update[T]' needs a @derive[toml] type: 'B' has no "
            "'@derive[toml]'");
    rejects("toml_update_wrong_value",
            "'toml.update[T]' needs a value of T ('A'), got C");
    rejects("settings_load_enum",
            "'settings.load[T]' needs a @derive[toml] struct for T, got "
            "'Mode'");
    rejects("settings_explain_sum",
            "'settings.explain[T]' needs a @derive[toml] struct for T, got "
            "'S'");
    rejects("settings_load_underived",
            "'settings.load[T]' needs a @derive[toml] type: 'B' has no "
            "'@derive[toml]'");
    rejects("settings_alias_shadows",
            "'import settings as app' shadows the parameter 'app' of "
            "'settings.load[T]'; pick another alias");
    rejects("settings_toml_alias_shadows",
            "'import toml as files' shadows the parameter 'files' of "
            "'settings.load[T]'; pick another alias");
    rejects("toml_alias_shadows",
            "'@derive[toml]' on 'A': the import alias 'path' shadows a name "
            "the derived code uses; pick another alias");
    rejects("toml_alias_shadows_update",
            "'@derive[toml]' on 'A': the import alias 'doc' shadows a name "
            "the derived code uses; pick another alias");
    rejects("toml_alias_local_prefix",
            "'@derive[toml]' on 'A': the import alias 'tqt' shadows a name "
            "the derived code uses; pick another alias");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_toml_derive_refusals);
    RUN_TEST(test_toml_derive_reserved_names);
    RUN_TEST(test_toml_derive_self_reach);
    RUN_TEST(test_toml_derive_call_sites);
    return UNITY_END();
}
