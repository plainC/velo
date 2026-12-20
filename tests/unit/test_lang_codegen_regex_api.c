/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_regex_api.c
 * @brief regex's compiled pattern (gitea #1129): both backends answer the
 *        ABSOLUTE text below (tests/lang_cases/codegen/126_regex_compile.velo
 *        spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "velo/lang/regexlang.h"
#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every rule a pattern can break names its byte offset: a missing ')' and an
 * unterminated class name the opening byte, the rest the offending one. */
void
test_regex_compile_errors(void)
{
    assert_codegen_loaded_pure_out(
        "regex_compile_errors",
        "( | missing ')' | 0\n"
        "ab(c | missing ')' | 2\n"
        "a) | unbalanced ')' | 1\n"
        "x[ab | unterminated character class | 1\n"
        "a\\ | trailing backslash | 1\n"
        "\\xZZ | \\x needs two hex digits | 0\n"
        "[\\x1] | \\x needs two hex digits | 1\n"
        "(?P<x>a) | unsupported '(?' group (only '(?:' and '(?i)') | 0\n"
        "[a-\\d] | class range ending in a class escape | 1\n"
        "[a(] | '[' or '(' inside a character class | 2\n"
        "(?:a | missing ')' | 0\n"
        " | 0 groups\n"
        "a|b | 0 groups\n"
        "(a)(?:b)(c(d)) | 3 groups\n"
        "\\d+-(\\w*) | 1 groups\n");
}

/* A letter or digit escape the engine does not define (\\p{L}, \\1, \\A) is
 * refused at its backslash, never matched as the plain letter. */
void
test_regex_compile_unsupported_escape(void)
{
    assert_codegen_loaded_pure_out("regex_unsupported_escape",
                                   "\\p{L} | unsupported escape | 0\n"
                                   "\\P{L} | unsupported escape | 0\n"
                                   "a\\pL | unsupported escape | 1\n"
                                   "[\\p{L}] | unsupported escape | 1\n"
                                   "[a-\\p] | unsupported escape | 3\n"
                                   "\\1 | unsupported escape | 0\n"
                                   "\\A | unsupported escape | 0\n"
                                   "(\\Z) | unsupported escape | 1\n"
                                   "[\\b] | unsupported escape | 1\n"
                                   "[a\\B] | unsupported escape | 2\n"
                                   "\\d\\w\\s\\D\\W\\S | ok\n"
                                   "\\b\\B | ok\n"
                                   "\\x41\\n\\t | ok\n"
                                   "\\.\\+\\\\\\- | ok\n"
                                   "[\\d\\n\\x41\\.] | ok\n");
}

/* What Python's `re` refuses is refused, at the byte the rule breaks: an
 * unterminated class (a leading `]` is a member) and a reversed range, a bound
 * whose max is below its min and a quantifier on a quantifier (a `+` there is
 * Python's possessive form). A lazy bound compiles and takes the least. */
void
test_regex_compile_refuses_what_python_refuses(void)
{
    assert_codegen_loaded_pure_out(
        "regex_compile_refuses_what_python_refuses",
        "[] | unterminated character class | 0\n"
        "[^] | unterminated character class | 0\n"
        "x[z-a] | reversed character range | 2\n"
        "a{2,1} | min repeat greater than max repeat | 2\n"
        "a** | multiple repeat | 2\n"
        "a{2}* | multiple repeat | 4\n"
        "a?* | multiple repeat | 2\n"
        "(a)+{3} | multiple repeat | 4\n"
        "a*?? | multiple repeat | 3\n"
        "a*+ | possessive quantifier is not supported | 2\n"
        "[a-c]{1,2}+ | possessive quantifier is not supported | 10\n"
        "a{2}? | True\n"
        "a{1,3}?b | False\n"
        "[a-a] | False\n"
        "a*? | True\n"
        "a+? | True\n"
        "a?? | False\n"
        "a{x | False\n"
        "[]a] | False\n"
        "[^]a] | False\n"
        "[\"a\", \"aa\"]\n"
        "[\"aa\", \"aa\"]\n"
        "[\"]a]\"]\n");
}

/* Groups nest 250 deep (PCRE2's default limit) and no deeper, on both
 * backends: refused at the '(' that opens one too many, 100,000 deep too,
 * where the compiler's recursion used to exhaust the C stack. */
void
test_regex_compile_nesting_bound(void)
{
    assert_codegen_loaded_pure_out("regex_compile_nesting_bound",
                                   "250 | ok\n"
                                   "251 | groups nested too deep | 750\n"
                                   "capturing 251 | groups nested too deep "
                                   "| 748\n"
                                   "100000 | groups nested too deep | 750\n"
                                   "siblings | ok\n"
                                   "True\n");
}

/* The program cap: refused at the bound's `{` before it is expanded, or where
 * the program reaches the cap; a larger per-compile cap reaches the search
 * and the group count (gitea #1929). */
void
test_regex_compile_program_cap(void)
{
    assert_codegen_loaded_pure_out(
        "regex_compile_program_cap",
        "a{97} / 100 | ok 0\n"
        "a{98} / 100 | pattern too large | 5\n"
        "a{99} / 100 | pattern too large | 5\n"
        "a{0,97} / 200 | ok 0\n"
        "(ab){24} / 100 | ok 1\n"
        "(ab){25} / 100 | pattern too large | 4\n"
        "(a{3}){8} / 30 | pattern too large | 6\n"
        "(a{2}){5} / 30 | ok 1\n"
        "a{65533} / 0 | ok 0\n"
        "a{65534} / 0 | pattern too large | 8\n"
        "a{65536} / 0 | pattern too large | 1\n"
        "((a{1000}){1000}){1000} / 0 | pattern too large | 10\n"
        "(?:(?:){1000}){1000} / 0 | pattern too large | 14\n"
        "a / -5 | max_program must be 0 or more, not -5 | -1\n"
        "big | ok 1\n"
        "big | 99000 100000\n");
}

/* A match that would spend more than its step budget is a RegexError on
 * every search; one under it answers as usual (gitea #1929). */
void
test_regex_step_budget(void)
{
    assert_codegen_loaded_pure_out(
        "regex_step_budget",
        "over | step budget exhausted (21000 steps) | -1\n"
        "one pass | none\n"
        "under | 0 3\n"
        "fullmatch | step budget exhausted (29008 steps) | -1\n"
        "search_from | step budget exhausted (37016 steps) | -1\n"
        "roomy | 0 201\n"
        "negative | max_steps must be 0 or more, not -1 | -1\n");
}

/* Searches sharing one budget are charged together (sed's s///g line). */
void
test_regex_step_budget_within(void)
{
    assert_codegen_loaded_pure_out(
        "regex_step_budget_within",
        "33558336 33558336\n"
        "100 100\n"
        "span | 0 61 | True\n"
        "first | True\n"
        "second | step budget exhausted (99 steps) | -1 | 0\n"
        "spent | step budget exhausted (99 steps) | -1 | 0\n"
        "past end | -1 -1 | True | 60\n");
}

/* The same walk in a spawned task (each match parks in quanta) charges
 * the budget exactly as the plain one does. */
void
test_regex_step_budget_parked(void)
{
    assert_codegen_loaded_pure_out(
        "regex_step_budget_parked",
        "-1 -1 | 88023 | -1 -1 | 176046 | -1 -1 | 264069\n"
        "-1 -1 | 88023 | -1 -1 | 176046 | -1 -1 | 264069\n");
}

/* The one-shot helpers spend the default budget, and the epsilon closure a
 * byte expands is charged: (?:a?){20000}c over 20000 bytes would run for
 * seconds on SEARCH, MATCH and LEFTMOST alike (gitea #1929). */
void
test_regex_step_budget_helpers(void)
{
    assert_codegen_loaded_pure_out(
        "regex_step_budget_helpers",
        "search | step budget exhausted (33714432 steps) | -1\n"
        "groups | step budget exhausted (33714432 steps) | -1\n"
        "search_span | step budget exhausted (33714432 steps) | -1\n");
}

/* A quantifier with nothing before it in its branch, or after an assertion,
 * is refused at its offset, as Python's `re` refuses it; a bound with no min
 * counts from 0. */
void
test_regex_compile_nothing_to_repeat(void)
{
    assert_codegen_loaded_pure_out("regex_compile_nothing_to_repeat",
                                   "a|* | nothing to repeat | 2\n"
                                   "{2}a | nothing to repeat | 0\n"
                                   "(*) | nothing to repeat | 1\n"
                                   "a|{1,2} | nothing to repeat | 2\n"
                                   "{,3} | nothing to repeat | 0\n"
                                   "^* | nothing to repeat | 1\n"
                                   "\\b+ | nothing to repeat | 2\n"
                                   "(?i)? | nothing to repeat | 4\n"
                                   "a{,3} | ok\n"
                                   "a{,} | ok\n"
                                   "{} | ok\n"
                                   "()* | ok\n"
                                   "True\nTrue\nTrue\nFalse\n"
                                   "[\"aa\", \"a\"]\n");
}

/* A Match tells a group that did not take part (None) from one that matched
 * empty ("") and both from a group number the pattern lacks (RegexError,
 * pos -1); search_from and fullmatch answer None where nothing matches. */
void
test_regex_match_groups(void)
{
    assert_codegen_loaded_pure_out("regex_match_groups",
                                   "  0 '12' 3 5\n"
                                   "  1 '12' 3 5\n"
                                   "  2 None -1 -1\n"
                                   "  3 '' 5 5\n"
                                   "no such group: 4 | -1\n"
                                   "no such group: -1 | -1\n"
                                   "  0 '34xyy' 6 11\n"
                                   "  1 '34' 6 8\n"
                                   "  2 'x' 8 9\n"
                                   "  3 'yy' 9 11\n"
                                   "True True\n"
                                   "True True True\n"
                                   "  0 'aaa' 0 3\n"
                                   "  1 '' 0 0\n"
                                   "  2 'aaa' 0 3\n"
                                   "  0 '' 0 0\n"
                                   "missing ')' at byte 3 | no such group: "
                                   "2\n");
}

/* Every helper answers a pattern that does not compile as a RegexError
 * naming the rule and the byte offset; so does a Regex built by hand. */
void
test_regex_bad_pattern_errors(void)
{
    assert_codegen_loaded_pure_out(
        "regex_bad_pattern_errors",
        "search | missing ')' | 1\n"
        "fullmatch | unterminated character class | 0\n"
        "group | missing ')' | 1\n"
        "groups | missing ')' | 1\n"
        "search_group | missing ')' | 1\n"
        "search_groups | missing ')' | 1\n"
        "search_span | unbalanced ')' | 2\n"
        "search_span_from | missing ')' | 1\n"
        "group_count | unterminated character class | 1\n"
        "hand-built search | missing ')' | 1\n"
        "hand-built group | missing ')' | 1\n");
}

/* A Match's group as a `match` subject through `!` (`match m.group(1)!:`)
 * lowers natively; the other block contexts are test_lang_codegen_pysmall's
 * (the park hoist binds the subject). */
void
test_match_subject_bang_regex_group(void)
{
    assert_codegen_loaded_pure_out("match_subject_bang_regex_group",
                                   "12\n"
                                   "None\n"
                                   "no such group: 3 | -1\n");
}

/* A match whose caller can park yields its thread every 65536 thread-steps
 * (gitea #1929 slice C): on one scheduler a ticker spawned after a long
 * match reports first (it never could while the match held the thread). */
void
test_regex_yield_lets_a_sibling_run(void)
{
    assert_codegen_loaded_pure_out(
        "regex_yield_lets_a_sibling_run",
        "ticker\n"
        "matcher | step budget exhausted (33714432 steps) | -1\n");
}

/* Yielding changes who runs meanwhile, never the answer: the helpers of
 * regex_step_budget_helpers fail at the same step where they yield
 * (DEC-1929-5). */
void
test_regex_yield_same_budget(void)
{
    assert_codegen_loaded_pure_out(
        "regex_yield_same_budget",
        "search | step budget exhausted (33714432 steps) | -1\n"
        "groups | step budget exhausted (33714432 steps) | -1\n"
        "search_span | step budget exhausted (33714432 steps) | -1\n"
        "found | True\n");
}

/* A NUL in the subject is a byte, on both backends (gitea #1961). */
void
test_regex_nul_text(void)
{
    assert_codegen_loaded_pure_out(
        "regex_nul_text", "True\nTrue\nTrue\nFalse\nFalse\nTrue\nTrue\n"
                          "[2, 3]\n");
}

/* The text of a match is passed by pointer and length, never copied: 100k
 * leftmost matches over 16 MB, each from the previous end, through the rows
 * both backends call (velo_regexlang_run_bytes), and one parked match
 * (run_prepare_bytes, stepped, finished, freed). A copy of the text per call
 * is 1.6 TB of memory traffic and fails the clock. */
void
test_regex_text_is_not_copied(void)
{
    size_t n = (size_t)16 * 1024 * 1024;
    char *text = malloc(n);
    TEST_ASSERT_NOT_NULL(text);
    memset(text, 'a', n);
    for (size_t i = 0; i < n; i += 20) {
        text[i] = 'x';
    }
    clock_t t0 = clock();
    int64_t from = 0;
    char out[VELO_REGEXLANG_RUN_TEXT_MAX];
    for (int calls = 0; calls < 100000; calls++) {
        size_t len = velo_regexlang_run_bytes("x", 1, text, n, 3, from, 0, 0,
                                              out, sizeof out);
        TEST_ASSERT_TRUE(len > 0);
        long long s = 0, e = 0;
        TEST_ASSERT_EQUAL_INT(2, sscanf(out, "M %lld %lld", &s, &e));
        from = (int64_t)e;
    }
    TEST_ASSERT_EQUAL_INT64(20 * 100000 - 19, from);
    velo_error_code_t err = VELO_SUCCESS;
    void *ctx =
        velo_regexlang_run_prepare_bytes("a+x", 3, text, n, 3, 0, 0, 0, &err);
    TEST_ASSERT_NOT_NULL(ctx);
    while (!velo_regexlang_run_step(ctx)) {
    }
    TEST_ASSERT_TRUE(velo_regexlang_run_finish_bytes(ctx, out, sizeof out) > 0);
    TEST_ASSERT_EQUAL_CHAR('M', out[0]);
    velo_regexlang_run_free(ctx);
    TEST_ASSERT_TRUE((double)(clock() - t0) / CLOCKS_PER_SEC < 5.0);
    free(text);
}

/* A cancel and a Domain deadline reach a long match at a yield: the
 * cancelled matcher never reports, the deadline's is a TaskFault (6). The
 * run record a cut match leaves is freed by the task's teardown (the ASan
 * tier and parity-asan.sh see it). */
void
test_regex_yield_cancel_and_deadline(void)
{
    assert_codegen_loaded_pure_out("regex_yield_cancel_and_deadline",
                                   "cancel\n"
                                   "after\n"
                                   "deadline matcher 6\n");
}

/* One caller that cannot park keeps the helper budgeted for every caller
 * (DEC-1929-4 (a)): the match holds the thread and reports first, with the
 * same answer. */
void
test_regex_yield_sync_caller(void)
{
    assert_codegen_loaded_pure_out(
        "regex_yield_sync_caller",
        "sync search | True\n"
        "matcher | step budget exhausted (33714432 steps) | -1\n"
        "ticker\n");
}

/* A local named like a C library function the emitter calls bare (the
 * spawn path's `calloc`/`free`) keeps its own C name, so a search that parks
 * compiles in a task holding one. */
void
test_regex_yield_libc_named_locals(void)
{
    assert_codegen_loaded_pure_out("regex_yield_libc_named_locals",
                                   "found | True\n"
                                   "True 28 1.5\n");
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
    RUN_TEST(test_regex_compile_errors);
    RUN_TEST(test_regex_compile_unsupported_escape);
    RUN_TEST(test_regex_compile_refuses_what_python_refuses);
    RUN_TEST(test_regex_compile_nothing_to_repeat);
    RUN_TEST(test_regex_compile_nesting_bound);
    RUN_TEST(test_regex_compile_program_cap);
    RUN_TEST(test_regex_match_groups);
    RUN_TEST(test_regex_nul_text);
    RUN_TEST(test_regex_text_is_not_copied);
    RUN_TEST(test_regex_bad_pattern_errors);
    RUN_TEST(test_regex_step_budget);
    RUN_TEST(test_regex_step_budget_helpers);
    RUN_TEST(test_regex_step_budget_within);
    RUN_TEST(test_regex_step_budget_parked);
    RUN_TEST(test_match_subject_bang_regex_group);
    RUN_TEST(test_regex_yield_lets_a_sibling_run);
    RUN_TEST(test_regex_yield_same_budget);
    RUN_TEST(test_regex_yield_cancel_and_deadline);
    RUN_TEST(test_regex_yield_sync_caller);
    RUN_TEST(test_regex_yield_libc_named_locals);
#endif
    return UNITY_END();
}
