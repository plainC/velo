/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_str_append.c
 * @brief `s = s + piece` and `s += piece` on both backends (gitea #418,
 *        tests/lang_cases/codegen/45_str_append.velo), and a literal longer
 *        than a C11 string literal may be (gitea #1398,
 *        tests/lang_cases/codegen/105_long_literals.velo).
 *
 * An append shares a buffer, and no older value may see it: each case holds an
 * old value somewhere and reads it afterwards, and its stdout is an ABSOLUTE
 * expectation, so both backends going wrong the same way still fails. One of
 * the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_str_append_aliases(void)
{
    assert_codegen_out("str_append_alias_keeps_its_bytes",
                       "41\na abbb 40\n41 42 False b c\n");
    assert_codegen_out("str_append_fork_from_one_value",
                       "x123A x123B x123C\nx123AAA x123BBB x123C\n");
    assert_codegen_out("str_append_in_containers_and_structs",
                       "k01 k01 k01 1 k0123\nFalse True True False\n");
    assert_codegen_out("str_append_slice_and_views",
                       "ab cd,ef,gh cd,ef,gh! ? 4 gh ab,cd,ef,gh,ij\n");
}

void
test_str_append_crossings(void)
{
    assert_codegen_out("str_append_capture_call_return",
                       "3\nc12! c12 c12-g-h c1234 c1234-g-h\n");
    assert_codegen_out("str_append_across_send_and_spawn",
                       "m12|m1234 3\nm123456\n");
    assert_codegen_out("str_append_across_yield_and_park",
                       "gy gyzy gyzyzy gyzyzyzy\npq pqrs\n");
}

void
test_str_append_edges(void)
{
    assert_codegen_out("str_append_self_and_empty",
                       "0\nabababab\nabababab ababababc\n"
                       "3 5 b\"\\x00a\\x00\" b\"\\x00a\\x00zy\"\n");
    assert_codegen_out("str_append_chain_and_order",
                       "s123 s123ab [1, 2, 3]\n44 x\n47\n");
    assert_codegen_out("str_append_piece_faults_keeps_the_old_value",
                       "odd f12e\nodd f12ee\nf12ee\n");
    assert_codegen_out("str_append_inner_scope_rewinds",
                       "rxxxxxx\n48 rxxxxxxb\n");
}

/* What reads the byte past a string's end: it must not read on. */
void
test_str_append_c_readers(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_out(
        "str_append_c_readers_of_an_old_value",
        "123 12345 12345 12345.5\n3 123 5 12345 7\n2\n3 3 12345\n");
    assert_codegen_out("str_append_c_reader_of_a_spawn_shared_value",
                       "5\nabcdefg\n");
    assert_codegen_out("str_append_c_pointer_into_a_spawn_shared_value",
                       "3 1\nabcdefg\n");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C function");
#endif
}

/* A file line aliases the read buffer: C must still read its own length. */
void
test_str_lines_of_a_file_to_c(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_out("str_lines_of_a_file_to_c", "2 5 1 12345 7\n");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C function");
#endif
}

/* A spawn must close the tail before a child can reach a str: what that
 * prevents is a one-byte race, which no output shows. This reads the emitted C;
 * the VM's close in its SPAWN arm is pinned by
 * str_append_c_pointer_into_a_spawn_shared_value above. */
void
test_str_append_spawn_closes_the_tail(void)
{
    char *src =
        velo_case("codegen", "str_append_c_reader_of_a_spawn_shared_value");
    TEST_ASSERT_NOT_NULL(src);
    char *c = emit_program_text(src);
    TEST_ASSERT_NOT_NULL(c);
    const char *close = strstr(c, "velo_arena_tail_close(velo__arena);");
    const char *spawn = strstr(c, "velo__nursery_spawn");
    TEST_ASSERT_NOT_NULL(close);
    TEST_ASSERT_NOT_NULL(spawn);
    TEST_ASSERT_TRUE(close < spawn);
    TEST_ASSERT_NOT_NULL(strstr(c, "velo_cgstr_append(velo__arena, s, "));
    free(c);
    free(src);
}

void
test_str_append_block_contexts(void)
{
    assert_codegen_out("str_append_block_contexts",
                       "lm. lm.n.\nbi01ww67df\nbi01ww67df!\n");
}

/* gitea #1398: a 10 KB const str (a static byte array in the C) reads the
 * same from a task, a method and an equal local literal. */
void
test_long_literal_text(void)
{
    assert_codegen_out("long_literal_text",
                       "10349 000 the q running\n10349 True True\nTrue\n");
}

/* gitea #1398: `\t \" \\` and a two-byte UTF-8 char at bytes 4090..4095,
 * a three-byte one at the end, the 4095-byte (C literal) / 4096-byte (byte
 * array) boundary, a 4200-byte bytes literal and a 5489-byte `__doc__`. */
void
test_long_literal_escapes(void)
{
    assert_codegen_out("long_literal_escapes",
                       "8129 8129 9 34 92 195 169 63\n"
                       "xxxx\t\"\\|\xe2\x82\xacz\n"
                       "4095 4096 ab True\n4200 0 255 255\n"
                       "5489 word0  word699\n");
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
    RUN_TEST(test_str_append_aliases);
    RUN_TEST(test_str_append_crossings);
    RUN_TEST(test_str_append_edges);
    RUN_TEST(test_str_append_c_readers);
    RUN_TEST(test_str_lines_of_a_file_to_c);
    RUN_TEST(test_str_append_spawn_closes_the_tail);
    RUN_TEST(test_str_append_block_contexts);
    RUN_TEST(test_long_literal_text);
    RUN_TEST(test_long_literal_escapes);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
