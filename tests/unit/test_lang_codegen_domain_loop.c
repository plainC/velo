/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_domain_loop.c
 * @brief A park-free loop in a `with Domain()` body holding an escape that
 *        leaves the Domain lowers as a resumable loop, so the escape takes
 *        the Domain's join, and agrees on both backends (gitea #1670,
 *        tests/lang_cases/codegen/135_domain_loop_bang.velo); so does a `!`
 *        nested in a statement's value there, `t += f()!` (gitea #1675,
 *        tests/lang_cases/codegen/138_domain_aug_bang.velo).
 *
 * The stdout is an ABSOLUTE expectation. One of the test_lang_codegen_*
 * binaries: the shared harness is lang_codegen_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every block context of a Domain body, each on a value and a failure. */
void
test_domain_loop_bang_blocks(void)
{
    assert_codegen_out(
        "domain_loop_bang_blocks",
        "after while 1\nerrdefer 3\ndefer 3\nslow 1\nctxs bad 3\n"
        "after while 3\ndefer 7\nslow 1\nctxs ok 7\nafter while 4\n"
        "errdefer 4\ndefer 4\nslow 1\nctxs bad 3\nafter while 6\n"
        "errdefer 9\ndefer 9\nslow 1\nctxs bad 3\nafter while 7\n"
        "errdefer 8\ndefer 8\nslow 1\nctxs bad 3\nerrdefer 4\ndefer 4\n"
        "slow 1\nctxs bad 4\nslow 2\ninner ok 0\nslow 2\n"
        "inner ok 7000\nslow 2\ninner bad -7\nslow 2\ninner bad 3\n"
        "slow 2\ninner bad 103\nslow 3\nsel ok 8\nslow 3\nsel bad 3\n"
        "slow 9\nbox ok 2\nslow 9\nbox ok 3\nslow 9\nbox bad 3\n");
}

/* The loop heads: a labelled break, two Domains left, a park-free fallible
 * pull, a File, and the iterables that lower through an index. */
void
test_domain_loop_bang_heads(void)
{
    (void)remove("domain_loop_bang.tmp"); /* a failed run's leftover */
    assert_codegen_out(
        "domain_loop_bang_heads",
        "slow 1\nlab bad 3\nslow 1\nlab bad 3\nslow 1\nlab ok 30\n"
        "slow 2\nslow 3\nnested ok 2\nslow 2\nslow 3\nnested bad 3\n"
        "slow 4\ntwo ok 6\nslow 4\ntwo bad 3\nslow 4\ntwo bad 3\n"
        "slow 5\nlines ok 4\nslow 5\nlines bad 3\nslow 6\nheads ok 62\n"
        "slow 6\nheads bad 3\nslow 6\nheads bad 3\nslow 6\n"
        "heads bad 3\nslow 6\nheads bad 3\nslow 6\nheads bad 3\n");
    (void)remove("domain_loop_bang.tmp");
}

/* Outside any Domain no escape owes a join, so a park-free loop holding a
 * `!` in an async task stays a C loop: the struct and the run_fn's prologue
 * (collect_async_locals, the scope-mark fields) ask loop_lowers_resumable
 * with the task named, as the run_fn's walk does, and field no resumable
 * loop's mark. */
void
test_domain_loop_bang_outside_keeps_c_loop(void)
{
    char *text = emit_program_text("\"\"\"m\"\"\"\n"
                                   "import time\n"
                                   "error struct Bad:\n"
                                   "    \"\"\"e\"\"\"\n"
                                   "    code: int\n"
                                   "task one(n: int) -> int ! Bad:\n"
                                   "    \"\"\"o\"\"\"\n"
                                   "    if n < 0:\n"
                                   "        fail Bad(n)\n"
                                   "    return n\n"
                                   "task slow(n: int) -> int:\n"
                                   "    \"\"\"s\"\"\"\n"
                                   "    time.sleep(1ms)\n"
                                   "    return n\n"
                                   "task run(n: int) -> int ! Bad:\n"
                                   "    \"\"\"r\"\"\"\n"
                                   "    r = slow(n)\n"
                                   "    mut t: int = 0\n"
                                   "    for j in range(3):\n"
                                   "        y = one(n - j)!\n"
                                   "        t += y\n"
                                   "    return t + r\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    match run(1):\n"
                                   "        case Bad(c):\n"
                                   "            print(c)\n"
                                   "        case v:\n"
                                   "            print(v)\n"
                                   "    return 0\n");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo__scope0_amark"),
                             "a park-free loop outside any Domain is no "
                             "resumable loop: its mark is a C local");
    free(text);
}

/* Cancelled by a deadline while parked in the escape join of a park-free
 * pull's `!`: the chain runs the block defer once. */
void
test_domain_loop_bang_cancelled(void)
{
    assert_codegen_out("domain_loop_bang_cancelled",
                       "block defer ran\nslow defer ran\n"
                       "kid top defer ran\nmain after block\n");
}

/* A `!` nested in a statement's value (`t += f()!`, `y = f()! + 1`, a print
 * argument, a str `+`, `return f()! * 10`) in every block context of a
 * Domain body, each on a value and a failure. */
void
test_domain_aug_bang_blocks(void)
{
    assert_codegen_out(
        "domain_aug_bang_blocks",
        "x 3.5\ndefer 184\nslow 1\nctxs ok 184\nerrdefer 0\ndefer 0\n"
        "slow 1\nctxs bad 3\nerrdefer 2\ndefer 2\nslow 1\nctxs bad 3\n"
        "errdefer 2\ndefer 2\nslow 1\nctxs bad 3\nerrdefer 2\ndefer 2\n"
        "slow 1\nctxs bad 3\nerrdefer -6\ndefer -6\nslow 1\nctxs bad 3\n"
        "errdefer 18\ndefer 18\nslow 1\nctxs bad 3\nerrdefer 64\n"
        "defer 64\nslow 1\nctxs bad 3\nerrdefer 70\ndefer 70\nslow 1\n"
        "ctxs bad 3\nerrdefer 170\ndefer 170\nslow 1\nctxs bad 30\n"
        "errdefer 170\ndefer 170\nslow 1\nctxs bad 3\ndefer 170\n"
        "slow 1\nctxs ok 3400\ny 1 2\nz4\nslow 2\nvals bad 3\nslow 2\n"
        "vals bad 3\nslow 2\nvals bad 3\ny 3 4\nslow 2\nvals bad 3\n"
        "y 11 12\nz14\n16\nslow 2\nvals ok 11\nslow 3\nslow 4\n"
        "two ok 2\nslow 3\nslow 4\ntwo bad 3\nslow 5\nsel ok 7\nslow 5\n"
        "sel bad 3\nslow 9\nbox ok 4\nslow 9\nbox ok 10\nslow 9\n"
        "box bad 3\n");
}

/* A `with open(...)` block in a Domain holding a `!` loop and an augmented
 * `!`, and a file written from such a loop. */
void
test_domain_aug_bang_file(void)
{
    (void)remove("domain_aug_bang.tmp"); /* a failed run's leftovers */
    (void)remove("domain_aug_bang2.tmp");
    assert_codegen_out(
        "domain_aug_bang_file",
        "in file -2\nafter file -2\nslow 1\nreadw ok -2\nerrdefer 1\n"
        "slow 1\nreadw bad dbl 3\nerrdefer 4\nslow 1\nreadw bad more 4\n"
        "errdefer 5\nslow 1\nreadw bad dbl 3\nin file 14\n"
        "after file 14\nslow 1\nreadw ok 14\nwrote 30\nslow 2\n"
        "writew ok 30\nline 8\nline 18\nline 30\nslow 2\n"
        "writew bad dbl 3\nline 4\n");
    (void)remove("domain_aug_bang.tmp");
    (void)remove("domain_aug_bang2.tmp");
}

/* An augmented `!` over a parking call in a Domain body: it lowers through
 * the park hoist (a root `!` over the parked temp), as it did before the
 * nested edge; a regression guard for that path beside the rest. */
void
test_domain_aug_bang_park(void)
{
    assert_codegen_out("domain_aug_bang_park",
                       "slow 1\ntop ok 27\nslow 1\ntop bad 3\nslow 1\n"
                       "top bad 3\n");
}

/* A `print` with a nested `!` under the pipe latch is an I/O park the sync
 * lowerer emits whole: in a Domain body, and in a recv loop's tail there,
 * it declines by name instead of reaching the emitter's join belt. */
void
test_domain_aug_bang_pipe_declines(void)
{
    assert_codegen_gate_declines("domain_aug_bang_pipe_print", 0);
    assert_codegen_gate_declines("domain_aug_bang_pipe_recv_tail", 0);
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
    RUN_TEST(test_domain_loop_bang_blocks);
    RUN_TEST(test_domain_loop_bang_heads);
    RUN_TEST(test_domain_loop_bang_outside_keeps_c_loop);
    RUN_TEST(test_domain_loop_bang_cancelled);
    RUN_TEST(test_domain_aug_bang_blocks);
    RUN_TEST(test_domain_aug_bang_file);
    RUN_TEST(test_domain_aug_bang_park);
    RUN_TEST(test_domain_aug_bang_pipe_declines);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
