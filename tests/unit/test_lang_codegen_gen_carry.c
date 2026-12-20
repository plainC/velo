/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_gen_carry.c
 * @brief A generator instance scope carries a binding across its rewinds
 *        (gitea #1232 step 2,
 * tests/lang_cases/codegen/107_gen_instance_carry.velo).
 *
 * The parity rows compile each case to C, run it and compare it to the VM;
 * the emission rows read the generated C (spaces and newlines squashed out)
 * and count the marks that open an instance and the copies that carry out of
 * it. One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The emitted C of a `codegen` case with every space, tab and newline
 * dropped, so a pin reads ORDER without reading indentation. */
static char *
case_text(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    char *w = text;
    for (const char *r = text; *r != '\0'; r++) {
        if (*r != ' ' && *r != '\t' && *r != '\n') {
            *w++ = *r;
        }
    }
    *w = '\0';
    return text;
}

static int
count_substr(const char *text, const char *needle)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, needle)) != NULL; p++) {
        n++;
    }
    return n;
}

/* Every carrying instance case runs the same on both backends. */
void
test_gen_carry_parity(void)
{
    assert_codegen("scope_rewind_instance_carry_accumulator");
    assert_codegen("scope_rewind_instance_carry_edges");
    assert_codegen("scope_rewind_instance_carry_return");
    assert_codegen("scope_rewind_instance_carry_fallible");
    assert_codegen("scope_rewind_instance_carry_async");
    assert_codegen("scope_rewind_instance_carry_gen_consumer");
    assert_codegen("scope_rewind_instance_carry_field");
    assert_codegen("scope_rewind_instance_carry_body_declared");
    assert_codegen("scope_rewind_instance_carry_body_declared_async");
    assert_codegen("scope_rewind_instance_carry_open_tail");
    assert_codegen("scope_rewind_instance_carry_nested_labels");
    assert_codegen("scope_rewind_instance_carry_outer_edges_async");
}

/* An instance that CARRIES opens with its mark and copies the binding out at
 * each of its rewinds: the end (a retained yield; an own `break` lands there
 * too), and each outer edge that leaves it (`break outer`, `continue outer`),
 * in the sync lowering and in the async one. The retained and abandoned
 * cases' `while` passes carry the same binding (one more copy each). Both
 * instances of the nested case are eligible, the inner one carrying. */
void
test_gen_carry_emission(void)
{
    static const struct {
        const char *name;
        int marks;
        int carries;
    } carried[] = {
        {"scope_rewind_instance_carry_retained_yield", 1, 2},
        {"scope_rewind_instance_carry_abandoned", 1, 2},
        {"scope_rewind_instance_carry_nested", 2, 1},
        {"scope_rewind_instance_carry_edges", 1, 3},
    };
    for (size_t i = 0; i < sizeof carried / sizeof carried[0]; i++) {
        char *t = case_text(carried[i].name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            carried[i].marks,
            count_substr(t, "_cf;velo_gen_"), /* the mark, then its floor */
            carried[i].name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            carried[i].carries, count_substr(t, "velo_cgstr_carry_rewind("),
            carried[i].name);
        free(t);
    }

    /* The async lowering keeps the mark in a task field. `go` carries `last`
     * three times (its end, `break outer`, `continue outer`); `main`'s own
     * loop carries `prev`, which this count leaves out. */
    char *t = case_text("scope_rewind_instance_carry_outer_edges_async");
    TEST_ASSERT_EQUAL_INT(
        1, count_substr(t, "velo__scope1_amark=velo_arena_mark(velo__arena);"));
    TEST_ASSERT_EQUAL_INT(3,
                          count_substr(t, "velo_cgstr_carry_rewind(velo__arena,"
                                          "&velo__t->velo__scope1_amark_cf,"
                                          "velo__t->velo__scope1_amark,"));
    free(t);
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_gen_carry_parity);
    RUN_TEST(test_gen_carry_emission);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
