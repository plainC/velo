/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_periodic.c
 * @brief Periodic work on both backends (gitea #24): the parking iterator
 *        protocol `def __next__(mut self)` iterated by `for` (PT-S3a) and the
 *        `periodic` module on it (PT-S3b), cases in
 *        tests/lang_cases/codegen/176_next_iter.velo; the `select` arm
 *        `case v = recv(ch):` (PT-S6), cases in
 *        tests/lang_cases/codegen/179_select_recv.velo.
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so a desugar that skips an element, runs
 * an `else` it should not, or loses the in-place advance fails on both. One of
 * the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* for-else on exhaustion and after a break, continue, a return from inside,
 * a labelled continue and break, a named iterable resumed by a second loop,
 * an unnamed one evaluated once, a never-ending one left by a break. */
void
test_next_iter_basic(void)
{
    assert_codegen_out("next_iter_basic",
                       "x 1\nx 2\nx 3\nexhausted\neven 2\neven 4\n"
                       "ret 5 -1\npair 0 1\npair 1 1\npaused at 2\n"
                       "resumed 3\nresumed 4\nresumed 5\nresumed 6\n"
                       "drained 6\nmade 3\nfrom made 1\nfrom made 2\n"
                       "from made 3\nf 2\nf 4\nf 6\nafter forever\n");
}

/* Every block context, a coop for, a tuple element unpacked, a struct
 * element and a generic iterator. */
void
test_next_iter_contexts(void)
{
    assert_codegen_out("next_iter_contexts",
                       "if 1\nelif 1\nelif 2\nelse 1\nwhile 0 1\nwhile 1 1\n"
                       "while 1 2\nnested a 1\nnested b 1\nmethod 6\narm 1\n"
                       "arm 2\nselect 10 1\nselect 10 2\ndomain 1\ndomain 2\n"
                       "child 6\nwrote 2\ncoop 1\ncoop 2\npair 1 101\n"
                       "pair 2 102\npoint 1 10\npoint 2 20\nrepeat hi\n"
                       "repeat hi\nrepeat 7\n");
}

/* A __next__ parked on a channel ends on the producer's sentinel; a cancel
 * and a Domain deadline reach a loop parked in a never-ending __next__. */
void
test_next_iter_park(void)
{
    assert_codegen_out("next_iter_park", "feed ended\nsum 30 sent 5\n"
                                         "ticks 1 2\ncancelled\n"
                                         "deadline True\n");
}

/* A label on the loop is the desugared `while`'s: `continue` and `break`
 * reach it, and its `else:` does not run after the break. A field iterable
 * is advanced in place. */
void
test_next_iter_labels_fields(void)
{
    assert_codegen_out("next_iter_labels_fields",
                       "top 1 0\ntop 2 0\ntop 2 1\ntop 2 2\nh.c.n 2\n"
                       "again 3\nagain 4\nagain 5\n");
}

/* `coop` rides onto the desugared `while`: its loop charges the budget,
 * which the same loop without `coop` does not. Parity cannot see a yield,
 * so the emitted C is read. */
void
test_next_iter_coop(void)
{
    assert_codegen_out("next_iter_coop", "coop 1\ncoop 2\n");
    char *src = velo_case("codegen", "next_iter_coop");
    TEST_ASSERT_NOT_NULL(src);
    char *c = emit_program_text(src);
    TEST_ASSERT_EQUAL_INT(1,
                          count_occurrences(c, "velo_coop_tick(&velo__coop)"));
    free(c);
    char *at = strstr(src, "    coop for");
    TEST_ASSERT_NOT_NULL(at);
    memmove(at + 4, at + 9, strlen(at + 9) + 1); /* drop `coop ` */
    c = emit_program_text(src);
    TEST_ASSERT_EQUAL_INT(0,
                          count_occurrences(c, "velo_coop_tick(&velo__coop)"));
    free(c);
    free(src);
}

/* Under the pipe latch a parking `__next__` that prints still lowers: the
 * `for` reaches it by an ordinary call, not the render walker. */
void
test_next_iter_pipe(void)
{
    assert_codegen_out("next_iter_pipe", "step 0\nx 1\nstep 1\nx 2\nstep 2\n");
}

/* `periodic.every` (PT-S3b): fixed delay left by a break and never early, a
 * fixed-rate child cancelled with its Domain; a period that is not positive
 * faults.
 * The instants are pinned under virtual time by the ctest periodic_tests. */
void
test_periodic_every(void)
{
    assert_codegen_out("periodic_every_loop",
                       "delay 0 0\ndelay 1 0\ndelay 2 0\nearly 0\ngot 0 1 2\n"
                       "cancelled\n");
    const char *mod = velo_lang_stdlib_source("periodic", 8);
    TEST_ASSERT_NOT_NULL(mod);
    assert_fault_position_in("periodic_every_bad_period", mod, "<periodic>",
                             "fault(f\"{who}: the period", "before\n", true,
                             "periodic.every: the period must be 1 to "
                             "4398046511104 ms, got 0");
    assert_fault_position_in("periodic_every_long_period", mod, "<periodic>",
                             "fault(f\"{who}: the period", "before\n", true,
                             "periodic.every: the period must be 1 to "
                             "4398046511104 ms, got 4398046511105");
}

/* periodic.ticker (PT-S5): a finite schedule of the program's own ends the
 * loop and runs its else, Every with a fixed delay, a Domain child cancelled;
 * no tick fires before its instant. */
void
test_periodic_ticker(void)
{
    assert_codegen_out("periodic_ticker_schedules",
                       "step 0\nstep 1\nstep 2\nended\nearly 0\n"
                       "got 0 1 2\ncancelled\n");
    const char *mod = velo_lang_stdlib_source("periodic", 8);
    TEST_ASSERT_NOT_NULL(mod);
    assert_fault_position_in("periodic_ticker_every_zero", mod, "<periodic>",
                             "fault(f\"{who}: the period", "before\n", true,
                             "periodic.Every: the period must be 1 to "
                             "4398046511104 ms, got 0");
    assert_fault_position_in("periodic_ticker_every_negative", mod,
                             "<periodic>", "fault(f\"{who}: the period",
                             "before\n", true,
                             "periodic.Every: the period must be 1 to "
                             "4398046511104 ms, got -5");
    assert_fault_position_in("periodic_ticker_every_long", mod, "<periodic>",
                             "fault(f\"{who}: the period", "before\n", true,
                             "periodic.Every: the period must be 1 to "
                             "4398046511104 ms, got 9223372036854775");
    assert_fault_position_in("periodic_ticker_stuck_schedule", mod,
                             "<periodic>",
                             "fault(\"periodic.ticker:", "before\n", true,
                             "periodic.ticker: next_after answered an instant "
                             "not after the one it was given");
    assert_fault_position_in("periodic_ticker_echo_schedule", mod, "<periodic>",
                             "fault(\"periodic.ticker:", "before\n", true,
                             "periodic.ticker: next_after answered an instant "
                             "not after the one it was given");
}

/* datetime.next_daily (PT-S4): Berlin's 2026 DST changes by fold=0, strictly
 * after, a fixed zone, Chatham's +13:45; zone_named's TzError; a time outside
 * the day or an instant outside years 1..9999 faults at datetime.velo's
 * line. wait_until is pinned under virtual time by the ctest periodic_tests.
 */
void
test_next_daily(void)
{
    assert_codegen_out("next_daily_dst",
                       "unknown Nowhere/Atlantis\n"
                       "2026-03-29T16:15:00+02:00\n"
                       "2026-10-25T16:15:00+01:00\n"
                       "2026-03-29T03:30:00+02:00\n"
                       "2026-10-25T02:30:00+02:00\n"
                       "2026-03-30T16:15:00+02:00\n82800000000\n"
                       "2026-04-05T02:00:00+13:45\n");
    const char *mod = velo_lang_stdlib_source("datetime", 8);
    TEST_ASSERT_NOT_NULL(mod);
    assert_fault_position_in("next_daily_bad_time", mod, "<datetime>",
                             "fault(f\"next_daily: {hour}", "before\n", true,
                             "next_daily: 24:00 is not a time of day");
    assert_fault_position_in("next_daily_out_of_range", mod, "<datetime>",
                             "fault(f\"next_daily: {t_us}", "before\n", true,
                             "next_daily: 9223372033254775807 is outside "
                             "years 1 to 9999");
}

/* A fault keeps its source line: inside __next__, and in the loop body. */
void
test_next_iter_faults(void)
{
    assert_fault_position_msg_after("next_iter_fault_in_next",
                                    "return self.xs[self.i]", "v 1\nv 2\n",
                                    "index out of range");
    assert_fault_position_msg_after("next_iter_fault_in_body",
                                    "print(\"at\", xs[v - 1])",
                                    "at 10\nat 20\n", "index out of range");
}

/* `case v = recv(ch):`: every element kind, every block context, the parks
 * (a child fed through a one-slot channel, beside a future arm, an empty
 * channel timed out and polled, a stream of strings), and a closed channel,
 * drained first, then faulting at the select, also when a close wakes it. */
void
test_select_recv(void)
{
    assert_codegen_out("select_recv_kinds",
                       "int 7\nfloat 2.5\nbool True\nstr hi 2\npoint 1 2\n"
                       "tuple 3 x\nnone\nsome 4\ncircle 3\nsquare 4\n"
                       "list 3 3\n");
    assert_codegen_out("select_recv_contexts",
                       "if 0\nelif 1\nelse 2\nwhile 0\nwhile 10\n"
                       "method 42\nmethod timeout\nmethod empty -1\n"
                       "match arm 5\nnested 1 2\nchild 10\ndomain 3\n"
                       "wrote 1\n");
    assert_codegen_out("select_recv_waits",
                       "sum 10 5\nchan 42\nfuture 22\ntimed out\npolled\n"
                       "strs 50 140 50\n");
    assert_fault_position_msg_after(
        "select_recv_drains_then_faults",
        "select:\n        case v = recv(c):\n            print(\"never\"",
        "drained 1\ndrained 2\n", "recv() on a closed, drained channel");
    assert_fault_position_msg_after("select_recv_close_wakes",
                                    "select:", "waiting\n",
                                    "recv() on a closed, drained channel");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_next_iter_basic);
    RUN_TEST(test_next_iter_contexts);
    RUN_TEST(test_next_iter_park);
    RUN_TEST(test_next_iter_labels_fields);
    RUN_TEST(test_next_iter_coop);
    RUN_TEST(test_next_iter_faults);
    RUN_TEST(test_next_iter_pipe);
    RUN_TEST(test_periodic_every);
    RUN_TEST(test_next_daily);
    RUN_TEST(test_periodic_ticker);
    RUN_TEST(test_select_recv);
#endif
    return UNITY_END();
}
