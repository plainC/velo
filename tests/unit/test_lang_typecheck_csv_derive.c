/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_csv_derive.c
 * @brief `@derive[csv]` and its call sites (docs/csv-design.md C2): each
 *        compile error, by message
 * (tests/lang_cases/typecheck/csv_derive.velo). The decoding itself is pinned
 * on both backends by test_lang_codegen_csv.c. Shared helpers:
 * lang_typecheck_harness.c.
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

/* The derive's own refusals, each at the type or the field: CSV is flat,
 * so a field is one cell. */
void
test_csv_derive_refusals(void)
{
    rejects("csv_derive_needs_import",
            "'@derive[csv]' on 'A' needs 'import csv' in its module");
    rejects("csv_derive_field_not_cell",
            "'@derive[csv]' on 'A': field 'x' of type List[int] is not a CSV "
            "cell (a cell is an int, float, bool, str, char or @derive[csv] "
            "enum, or one of them | None)");
    rejects("csv_derive_field_struct",
            "'@derive[csv]' on 'A': field 'b' of type B is not a CSV cell");
    rejects("csv_derive_field_enum_underived",
            "field 'm' of type Mode is not a CSV cell (add @derive[csv] to "
            "that type)");
    rejects("csv_derive_field_refined",
            "field 'n' of type Pos is not a CSV cell");
    rejects("csv_derive_has_from_csv",
            "'@derive[csv]' on 'A': it already declares from_csv — remove "
            "one");
    rejects("csv_derive_to_csv_positional_dialect",
            "too many positional arguments (expected 0)");
    rejects("csv_derive_has_to_csv",
            "'@derive[csv]' on 'A': it already declares to_csv — remove one");
    rejects("csv_derive_static_from_csv",
            "'from_csv' is both a '@staticmethod' and another member of 'A'");
    rejects("csv_derive_generic",
            "'@derive[csv]' on generic struct 'Box' is not supported");
    rejects("csv_derive_flags_enum",
            "'@derive[csv]' on '@flags' enum 'Perm' is not supported: a "
            "combination of flags has no member name to read");
    rejects("csv_derive_sum",
            "'@derive' on a sum type cannot derive 'csv' — the sum type "
            "targets are: json, toml");
    rejects("csv_derive_reserved_name",
            "'@derive[csv]' on 'cqx': a type name starting with 'cq' would "
            "collide with the derived code's locals");
    /* 80 defaulted fields: a minted task and a cloned default each. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "csv_derive_many_fields"));
}

/* The call sites name the call, not csv's or the minted code. */
void
test_csv_derive_call_sites(void)
{
    rejects("csv_decode_enum", "'csv.decode[T]' needs a @derive[csv] struct "
                               "for T (a row is a struct)");
    rejects("csv_decode_underived",
            "'csv.decode[T]' needs a @derive[csv] type: 'B' has no "
            "'@derive[csv]'");
    rejects("csv_bind_not_a_type",
            "'csv.bind[T]' needs a @derive[csv] struct for T");
    rejects("csv_from_csv_underived",
            "'from_csv' needs a @derive[csv] type: 'B' has no "
            "'@derive[csv]'");
    rejects("csv_encode_not_a_list",
            "'csv.encode' needs a List of a @derive[csv] struct, got A");
    rejects("csv_encode_underived",
            "'csv.encode' needs a List of a @derive[csv] struct, got List[B]");
    rejects("csv_encode_index_enum",
            "'csv.encode[T]' needs a @derive[csv] struct for T");
    rejects("csv_encode_not_the_named",
            "'csv.encode' needs a List of a @derive[csv] struct A, got "
            "List[C]");
    rejects("csv_alias_shadows",
            "'@derive[csv]' on 'A': the import alias 'xs' shadows a name the "
            "derived code uses; pick another alias");
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case_loaded("typecheck", "csv_encode_empty_named"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_csv_derive_refusals);
    RUN_TEST(test_csv_derive_call_sites);
    return UNITY_END();
}
