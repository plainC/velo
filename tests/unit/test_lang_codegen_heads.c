/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_heads.c
 * @brief The C heads the emitter writes for a velo condition
 *        (tests/lang_cases/codegen/91_cond_heads.velo).
 *
 * gitea #1236: an equality that is the whole head of a C `if`/`while` must
 * not sit in a second pair of parentheses. clang's -Wparentheses-equality
 * (on by default, so on every Apple clang build of an emitted program) reads
 * `if ((a == b))` as a guarded `=` typo. gcc has no such warning, so the
 * emitted text is scanned here with clang's own rule. One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The index of the `)` closing the `(` at @p open, or 0 when unbalanced. */
static size_t
close_of(const char *text, size_t open)
{
    int depth = 0;
    for (size_t i = open; text[i] != '\0'; i++) {
        if (text[i] == '(') {
            depth++;
        } else if (text[i] == ')' && --depth == 0) {
            return i;
        }
    }
    return 0;
}

/* Does the head at [open, close] (its own parentheses included) hold one
 * parenthesized expression with an `==` at its top level, clang's
 * -Wparentheses-equality shape? */
static bool
head_is_paren_equality(const char *text, size_t open, size_t close)
{
    if (text[open + 1] != '(' || close_of(text, open + 1) != close - 1) {
        return false;
    }
    int depth = 0;
    for (size_t i = open + 2; i < close - 1; i++) {
        if (text[i] == '(') {
            depth++;
        } else if (text[i] == ')') {
            depth--;
        } else if (depth == 0 && text[i] == '=' && text[i + 1] == '=') {
            return true;
        }
    }
    return false;
}

/* The number of `if (`/`while (` heads in @p text in that shape. */
static int
count_paren_equality_heads(const char *text)
{
    static const char *const kw[] = {"if (", "while ("};
    int n = 0;
    for (size_t k = 0; k < sizeof kw / sizeof kw[0]; k++) {
        size_t kl = strlen(kw[k]);
        for (const char *p = text; (p = strstr(p, kw[k])) != NULL; p++) {
            size_t open = (size_t)(p - text) + kl - 1;
            size_t close = close_of(text, open);
            if (close != 0 && head_is_paren_equality(text, open, close)) {
                n++;
            }
        }
    }
    return n;
}

/* The scanner itself: the clang shape counts, everything around it does not. */
void
test_heads_scanner_reads_clangs_rule(void)
{
    TEST_ASSERT_EQUAL_INT(1, count_paren_equality_heads("if ((a == b)) {"));
    TEST_ASSERT_EQUAL_INT(1, count_paren_equality_heads("while ((a == b)) {"));
    TEST_ASSERT_EQUAL_INT(0, count_paren_equality_heads("if (a == b) {"));
    TEST_ASSERT_EQUAL_INT(0,
                          count_paren_equality_heads("if ((a == b) && c) {"));
    TEST_ASSERT_EQUAL_INT(0, count_paren_equality_heads("if ((f(a) != b)) {"));
    TEST_ASSERT_EQUAL_INT(0, count_paren_equality_heads("if ((a = b)) {"));
}

/* Every head shape in the case, on both backends, and no doubled parentheses
 * around an equality in the emitted text. */
void
test_equality_heads_are_unparenthesized(void)
{
    assert_codegen_value("cond_heads_equality", 2083);
    char *src = velo_case("codegen", "cond_heads_equality");
    TEST_ASSERT_NOT_NULL(src);
    char *text = emit_program_text(src);
    free(src);
    TEST_ASSERT_EQUAL_INT(0, count_paren_equality_heads(text));
    free(text);
}

/* The bind chain of an or of error variants (118_match_error_or.velo) heads
 * each `if` with one pair of parentheses. */
void
test_error_or_bind_heads_are_unparenthesized(void)
{
    char *src = velo_case("codegen", "match_error_or");
    TEST_ASSERT_NOT_NULL(src);
    char *text = emit_program_text(src);
    free(src);
    TEST_ASSERT_NOT_NULL(strstr(text, "velo__tag == "));
    TEST_ASSERT_EQUAL_INT(0, count_paren_equality_heads(text));
    free(text);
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
    RUN_TEST(test_heads_scanner_reads_clangs_rule);
    RUN_TEST(test_equality_heads_are_unparenthesized);
    RUN_TEST(test_error_or_bind_heads_are_unparenthesized);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
