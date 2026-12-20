/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_read_chunk.c
 * @brief `read(f, n)`, the bounded chunk read on a File (gitea #298), on both
 *        backends (tests/lang_cases/codegen/43_read_chunk.velo).
 *
 * Every case's stdout is an ABSOLUTE expectation, so a shared misreading of
 * EOF or a short read cannot agree with itself. The faults pin the exact
 * message on both backends. One of the test_lang_codegen_* binaries: the
 * shared harness is lang_codegen_harness.c.
 */

#include <stdbool.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* EOF and short reads: a 15-byte file at n = 4, and sizes around its length. */
void
test_read_chunk_eof_and_short_reads(void)
{
    assert_codegen_out("read_chunk_short_and_eof",
                       "4\n4\n4\n3\n15\nTrue\nTrue\n");
    assert_codegen_out("read_chunk_sizes", "xyz\n0\nxyz\n0\nx\ny\nz\n0\n0\n");
    assert_codegen_out("read_chunk_stdin_eof", "0\n0\n");
}

/* Where the cursor sits after a chunk, and a chunk is bytes not characters. */
void
test_read_chunk_cursor_and_bytes(void)
{
    assert_codegen_out("read_chunk_mixed_with_other_reads",
                       "one\ntwo\n three\nfo\nur\nfive\n0\n");
    assert_codegen_out("read_chunk_splits_utf8", "3\n3\n");
    assert_codegen_out("read_chunk_held_across_reads", "ab\ncd\nef\ngh\n");
}

/* Every block context both backends lower, and operand order. */
void
test_read_chunk_block_contexts(void)
{
    assert_codegen_out("read_chunk_block_contexts",
                       "01\n3\n4\none\nend\nabcdef\n");
    assert_codegen_out("read_chunk_in_domain_and_spawn", "2\n7\n10\n");
    assert_codegen_out("read_chunk_operands_once", "ab\n1\n2\n");
}

/* A bad size and a write-mode File fault; neither is an empty read. */
void
test_read_chunk_faults(void)
{
    assert_fault_position_msg("read_chunk_zero_faults", "c: str = read(f, 0)",
                              "read() max must be positive");
    assert_fault_position_msg("read_chunk_negative_faults",
                              "c: str = read(f, n)",
                              "read() max must be positive");
    assert_fault_position_msg("read_chunk_write_mode_faults",
                              "c: str = read(f, 4)", "read error");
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
    RUN_TEST(test_read_chunk_eof_and_short_reads);
    RUN_TEST(test_read_chunk_cursor_and_bytes);
    RUN_TEST(test_read_chunk_block_contexts);
    RUN_TEST(test_read_chunk_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
