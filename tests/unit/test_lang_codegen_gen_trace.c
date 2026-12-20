/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_gen_trace.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * The generator trace (`--trace-gen`) pins, the VM generator record pins
 * and a lazy generator whose consumer parks (split out of
 * test_lang_codegen_sums_generators.c).
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

#if VELO_CG_RUNS
/* THE GENERATOR TRACE PINS (gitea #568 S0, docs/generators-design.md §3.4;
 * the cases' own header is tests/lang_cases/codegen/24_gen_trace.velo). Each
 * pins the MERGED `--trace-gen` stream -- the program's lines with the
 * `@g<inst>.<seq>:<ev>` events between them -- as an ABSOLUTE literal, on both
 * backends where native lowers the shape, on the VM alone where it declines.
 * The interleaving IS the laziness proof: a both-backends-eager revert moves
 * every `yield` ahead of the consumer's lines and fails these, where parity
 * (both sides eager alike) passes everything but an infinite stream (F7). */
static void
test_codegen_trace_basic(void)
{
    assert_codegen_trace("trace_basic", "@g1.1:mint g mode=lazy parent=0\n"
                                        "p 0\n"
                                        "@g1.2:yield g k=0\n"
                                        "c 0\n"
                                        "p 1\n"
                                        "@g1.3:yield g k=1\n"
                                        "c 1\n"
                                        "p 2\n"
                                        "@g1.4:yield g k=2\n"
                                        "c 2\n"
                                        "g end\n"
                                        "@g1.5:done g\n"
                                        "@g1.6:free g why=exhaust\n");
}

static void
test_codegen_trace_break_defer(void)
{
    assert_codegen_trace("trace_break_defer",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "p 0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0\n"
                         "p 1\n"
                         "@g1.3:yield g k=1\n"
                         "c 1\n"
                         "g defer\n"
                         "@g1.4:free g why=break\n"
                         "after\n");
}

static void
test_codegen_trace_return_defer(void)
{
    assert_codegen_trace("trace_return_defer",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0\n"
                         "@g1.3:yield g k=1\n"
                         "c 1\n"
                         "g defer\n"
                         "@g1.4:free g why=return\n"
                         "work defer\n"
                         "r 1\n");
}

static void
test_codegen_trace_delegate_break(void)
{
    assert_codegen_trace("trace_delegate_break",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "outer start\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "ip 0\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "ip 1\n"
                         "@g2.3:yield inner k=1\n"
                         "@g1.3:yield outer k=1\n"
                         "c 1\n"
                         "inner defer\n"
                         "@g2.4:free inner why=break\n"
                         "outer defer\n"
                         "@g1.4:free outer why=break\n"
                         "after\n"
                         "@g3.1:mint outer mode=lazy parent=0\n"
                         "outer start\n"
                         "@g4.1:mint inner mode=lazy parent=3\n"
                         "ip 0\n"
                         "@g4.2:yield inner k=0\n"
                         "@g3.2:yield outer k=0\n"
                         "c2 0\n"
                         "inner end\n"
                         "inner defer\n"
                         "@g4.3:done inner\n"
                         "@g4.4:free inner why=exhaust\n"
                         "outer after\n"
                         "@g3.3:yield outer k=1\n"
                         "c2 100\n"
                         "outer defer\n"
                         "@g3.4:done outer\n"
                         "@g3.5:free outer why=exhaust\n");
}

static void
test_codegen_trace_fault_mid(void)
{
    assert_codegen_trace("trace_fault_mid", "@g1.1:mint g mode=lazy parent=0\n"
                                            "p 0\n"
                                            "@g1.2:yield g k=0\n"
                                            "c 10\n"
                                            "p 1\n"
                                            "@g1.3:yield g k=1\n"
                                            "c 20\n"
                                            "p 2\n"
                                            "@g1.4:fault g\n"
                                            "@g1.5:free g why=fault\n");
}

/* gitea #664: a `yield` whose VALUE faults hands nothing out, so no
 * `yield` event -- native's eager collect wrote one (it appended the fault's
 * zero default and traced before the statement's fault edge). The eager form
 * (the fault-position case) and the spawned form, both straight-line. */
static void
test_codegen_trace_yield_value_faults(void)
{
    assert_codegen_trace("fault_position_gen_eager_yield",
                         "@g1.1:mint gen mode=eager parent=0\n"
                         "@g1.2:fault gen\n"
                         "@g1.3:free gen why=fault\n");
    assert_codegen_trace("trace_spawned_yield_fault",
                         "@g1.1:mint g mode=spawn parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "@g1.3:fault g\n"
                         "@g1.4:free g why=fault\n");
}

static void
test_codegen_trace_fail_mid(void)
{
    assert_codegen_trace("trace_fail_mid", "@g1.1:mint g mode=lazy parent=0\n"
                                           "p 0\n"
                                           "@g1.2:yield g k=0\n"
                                           "c 0\n"
                                           "p 1\n"
                                           "@g1.3:yield g k=1\n"
                                           "c 1\n"
                                           "g defer\n"
                                           "@g1.4:fail g\n"
                                           "@g1.5:free g why=fail\n"
                                           "bad 2\n");
}

static void
test_codegen_trace_none_receiver(void)
{
    /* gitea #559 (#568 S5): the pull faults before the instance mints, on
     * both backends -- an empty stream, the eager form's below. Until S5
     * this pinned the body running (`t 3`). */
    assert_codegen_trace("trace_none_receiver", "");
}

/* The delegated form: the outer instance faults at its `yield from`, after
 * its first element; the inner instance never mints. */
static void
test_codegen_trace_none_receiver_delegated(void)
{
    assert_codegen_trace("trace_none_receiver_delegated",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 100\n"
                         "@g1.3:fault outer\n"
                         "@g1.4:free outer why=fault\n");
}

/* A generator named after the runtime's trace record or step outcome type
 * (gitea #1046): its state type is joined by the internal joint. */
static void
test_codegen_trace_gen_named_trace(void)
{
    assert_codegen_trace("trace_gen_named_trace",
                         "@g1.1:mint trace mode=lazy parent=0\n"
                         "@g1.2:yield trace k=0\n"
                         "t 0\n"
                         "@g1.3:yield trace k=1\n"
                         "t 1\n"
                         "@g1.4:done trace\n"
                         "@g1.5:free trace why=exhaust\n"
                         "@g2.1:mint trace_why mode=lazy parent=0\n"
                         "@g2.2:yield trace_why k=0\n"
                         "w 8\n"
                         "@g2.3:done trace_why\n"
                         "@g2.4:free trace_why why=exhaust\n"
                         "@g3.1:mint outcome mode=lazy parent=0\n"
                         "@g3.2:yield outcome k=0\n"
                         "o 9\n"
                         "@g3.3:done outcome\n"
                         "@g3.4:free outcome why=exhaust\n");
}

static void
test_codegen_trace_generic(void)
{
    assert_codegen_trace("trace_generic",
                         "@g1.1:mint rep[int] mode=lazy parent=0\n"
                         "p 0\n"
                         "@g1.2:yield rep[int] k=0\n"
                         "ci 7\n"
                         "p 1\n"
                         "@g1.3:yield rep[int] k=1\n"
                         "ci 7\n"
                         "@g1.4:done rep[int]\n"
                         "@g1.5:free rep[int] why=exhaust\n"
                         "@g2.1:mint rep[str] mode=lazy parent=0\n"
                         "p 0\n"
                         "@g2.2:yield rep[str] k=0\n"
                         "cs a\n"
                         "p 1\n"
                         "@g2.3:yield rep[str] k=1\n"
                         "cs a\n"
                         "@g2.4:done rep[str]\n"
                         "@g2.5:free rep[str] why=exhaust\n");
}

static void
test_codegen_trace_depth(void)
{
    assert_codegen_trace("trace_depth", "@g1.1:mint cd mode=lazy parent=0\n"
                                        "@g2.1:mint cd mode=lazy parent=1\n"
                                        "@g3.1:mint cd mode=lazy parent=2\n"
                                        "@g4.1:mint cd mode=lazy parent=3\n"
                                        "@g4.2:yield cd k=0\n"
                                        "@g3.2:yield cd k=0\n"
                                        "@g2.2:yield cd k=0\n"
                                        "@g1.2:yield cd k=0\n"
                                        "c 0\n"
                                        "@g4.3:done cd\n"
                                        "@g4.4:free cd why=exhaust\n"
                                        "@g3.3:yield cd k=1\n"
                                        "@g2.3:yield cd k=1\n"
                                        "@g1.3:yield cd k=1\n"
                                        "c 1\n"
                                        "@g3.4:done cd\n"
                                        "@g3.5:free cd why=exhaust\n"
                                        "@g2.4:yield cd k=2\n"
                                        "@g1.4:yield cd k=2\n"
                                        "c 2\n"
                                        "@g2.5:done cd\n"
                                        "@g2.6:free cd why=exhaust\n"
                                        "@g1.5:yield cd k=3\n"
                                        "c 3\n"
                                        "@g1.6:done cd\n"
                                        "@g1.7:free cd why=exhaust\n"
                                        "t 6\n");
}

static void
test_codegen_trace_nested_named(void)
{
    assert_codegen_trace("trace_nested_named",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "p a 0\n"
                         "@g1.2:yield g k=0\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "p b 0\n"
                         "@g2.2:yield g k=0\n"
                         "c 0 0\n"
                         "p b 1\n"
                         "@g2.3:yield g k=1\n"
                         "c 0 1\n"
                         "p b 2\n"
                         "@g2.4:yield g k=2\n"
                         "c 0 2\n"
                         "defer b\n"
                         "@g2.5:done g\n"
                         "@g2.6:free g why=exhaust\n"
                         "p a 1\n"
                         "@g1.3:yield g k=1\n"
                         "@g3.1:mint g mode=lazy parent=0\n"
                         "p b 0\n"
                         "@g3.2:yield g k=0\n"
                         "c 1 0\n"
                         "p b 1\n"
                         "@g3.3:yield g k=1\n"
                         "c 1 1\n"
                         "defer b\n"
                         "@g3.4:free g why=break\n"
                         "defer a\n"
                         "@g1.4:free g why=break\n"
                         "after\n");
}

static void
test_codegen_trace_eager_vs_lazy(void)
{
    assert_codegen_trace("trace_eager_vs_lazy",
                         "@g1.1:mint g mode=eager parent=0\n"
                         "p 0\n"
                         "@g1.2:yield g k=0\n"
                         "p 1\n"
                         "@g1.3:yield g k=1\n"
                         "@g1.4:done g\n"
                         "@g1.5:free g why=exhaust\n"
                         "ce 0\n"
                         "ce 1\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "p 0\n"
                         "@g2.2:yield g k=0\n"
                         "cl 0\n"
                         "p 1\n"
                         "@g2.3:yield g k=1\n"
                         "cl 1\n"
                         "@g2.4:done g\n"
                         "@g2.5:free g why=exhaust\n"
                         "@g3.1:mint g mode=eager parent=0\n"
                         "p 0\n"
                         "@g3.2:yield g k=0\n"
                         "p 1\n"
                         "@g3.3:yield g k=1\n"
                         "p 2\n"
                         "@g3.4:yield g k=2\n"
                         "@g3.5:done g\n"
                         "@g3.6:free g why=exhaust\n"
                         "n 3\n");
}

static void
test_codegen_trace_live_locals(void)
{
    assert_codegen_trace("trace_live_locals",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0 shared 1\n"
                         "@g1.3:yield g k=1\n"
                         "c 01 shared 2\n"
                         "@g1.4:yield g k=2\n"
                         "c 012 shared 3\n"
                         "buf 3 acc 3\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n"
                         "shared [0, 10, 20]\n");
}

static void
test_codegen_trace_struct_elems(void)
{
    assert_codegen_trace("trace_struct_elems",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "@g1.3:yield g k=1\n"
                         "@g1.4:yield g k=2\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n"
                         "t 3\n");
}

static void
test_codegen_trace_infinite(void)
{
    assert_codegen_trace("trace_infinite", "@g1.1:mint nat mode=lazy parent=0\n"
                                           "@g1.2:yield nat k=0\n"
                                           "@g1.3:yield nat k=1\n"
                                           "@g1.4:yield nat k=2\n"
                                           "@g1.5:yield nat k=3\n"
                                           "@g1.6:yield nat k=4\n"
                                           "@g1.7:yield nat k=5\n"
                                           "@g1.8:yield nat k=6\n"
                                           "@g1.9:yield nat k=7\n"
                                           "@g1.10:yield nat k=8\n"
                                           "@g1.11:yield nat k=9\n"
                                           "@g1.12:yield nat k=10\n"
                                           "@g1.13:yield nat k=11\n"
                                           "@g1.14:free nat why=break\n"
                                           "t 36\n");
}

static void
test_codegen_trace_method_self(void)
{
    assert_codegen_trace("trace_method_self",
                         "@g1.1:mint Ctr.ticks mode=lazy parent=0\n"
                         "@g1.2:yield Ctr.ticks k=0\n"
                         "@g2.1:mint Ctr.ticks mode=lazy parent=0\n"
                         "@g2.2:yield Ctr.ticks k=0\n"
                         "c 1 2 2\n"
                         "@g2.3:yield Ctr.ticks k=1\n"
                         "c 1 3 3\n"
                         "@g2.4:done Ctr.ticks\n"
                         "@g2.5:free Ctr.ticks why=exhaust\n"
                         "@g1.3:yield Ctr.ticks k=1\n"
                         "@g3.1:mint Ctr.ticks mode=lazy parent=0\n"
                         "@g3.2:yield Ctr.ticks k=0\n"
                         "c 4 5 5\n"
                         "@g3.3:yield Ctr.ticks k=1\n"
                         "c 4 6 6\n"
                         "@g3.4:done Ctr.ticks\n"
                         "@g3.5:free Ctr.ticks why=exhaust\n"
                         "@g1.4:done Ctr.ticks\n"
                         "@g1.5:free Ctr.ticks why=exhaust\n"
                         "n 6\n");
}

static void
test_codegen_trace_spawned(void)
{
    assert_codegen_trace("trace_spawned", "spawned\n"
                                          "@g1.1:mint g mode=spawn parent=0\n"
                                          "p 0\n"
                                          "@g1.2:yield g k=0\n"
                                          "p 1\n"
                                          "@g1.3:yield g k=1\n"
                                          "p 2\n"
                                          "@g1.4:yield g k=2\n"
                                          "@g1.5:done g\n"
                                          "@g1.6:free g why=exhaust\n"
                                          "len 3\n");
}

static void
test_codegen_trace_mem_chain(void)
{
    assert_codegen_trace("trace_mem_chain", "@g1.1:mint cd mode=lazy parent=0\n"
                                            "@g2.1:mint cd mode=lazy parent=1\n"
                                            "@g3.1:mint cd mode=lazy parent=2\n"
                                            "@g3.2:yield cd k=0\n"
                                            "@g2.2:yield cd k=0\n"
                                            "@g1.2:yield cd k=0\n"
                                            "@g3.3:yield cd k=1\n"
                                            "@g2.3:yield cd k=1\n"
                                            "@g1.3:yield cd k=1\n"
                                            "@g3.4:yield cd k=2\n"
                                            "@g2.4:yield cd k=2\n"
                                            "@g1.4:yield cd k=2\n"
                                            "@g3.5:done cd\n"
                                            "@g3.6:free cd why=exhaust\n"
                                            "@g2.5:done cd\n"
                                            "@g2.6:free cd why=exhaust\n"
                                            "@g1.5:done cd\n"
                                            "@g1.6:free cd why=exhaust\n"
                                            "t 3\n");
}

static void
test_codegen_trace_continue_defer(void)
{
    assert_codegen_trace("trace_continue_defer",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0\n"
                         "d 0\n"
                         "skip 1\n"
                         "@g1.3:yield g k=1\n"
                         "d 2\n"
                         "skip 3\n"
                         "@g1.4:yield g k=2\n"
                         "c 4\n"
                         "d 4\n"
                         "skip 5\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n");
}

static void
test_codegen_trace_gen_in_gen_arg(void)
{
    assert_codegen_trace("trace_gen_in_gen_arg",
                         "@g1.1:mint g mode=eager parent=0\n"
                         "p 3 0\n"
                         "@g1.2:yield g k=0\n"
                         "p 3 1\n"
                         "@g1.3:yield g k=1\n"
                         "p 3 2\n"
                         "@g1.4:yield g k=2\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n"
                         "@g2.1:mint sum_of mode=lazy parent=0\n"
                         "@g2.2:yield sum_of k=0\n"
                         "c 0\n"
                         "@g2.3:yield sum_of k=1\n"
                         "c 1\n"
                         "@g2.4:yield sum_of k=2\n"
                         "c 3\n"
                         "@g2.5:done sum_of\n"
                         "@g2.6:free sum_of why=exhaust\n"
                         "@g3.1:mint g mode=lazy parent=0\n"
                         "p 2 0\n"
                         "@g3.2:yield g k=0\n"
                         "@g4.1:mint g mode=lazy parent=0\n"
                         "p 2 0\n"
                         "@g4.2:yield g k=0\n"
                         "ab 0 0\n"
                         "p 2 1\n"
                         "@g4.3:yield g k=1\n"
                         "ab 0 1\n"
                         "@g4.4:done g\n"
                         "@g4.5:free g why=exhaust\n"
                         "p 2 1\n"
                         "@g3.3:yield g k=1\n"
                         "@g5.1:mint g mode=lazy parent=0\n"
                         "p 2 0\n"
                         "@g5.2:yield g k=0\n"
                         "ab 1 0\n"
                         "p 2 1\n"
                         "@g5.3:yield g k=1\n"
                         "ab 1 1\n"
                         "@g5.4:done g\n"
                         "@g5.5:free g why=exhaust\n"
                         "@g3.4:done g\n"
                         "@g3.5:free g why=exhaust\n");
}

static void
test_codegen_trace_none_receiver_eager(void)
{
    assert_codegen_trace("trace_none_receiver_eager", "");
}

/* The STEP WALKER's exit edges (S0 review Blockers 1-2): a break / return /
 * fail / named break out of a delegation loop INSIDE a generator body ends
 * that inner instance at the edge with the edge's own `why`, and an
 * abandoned instance's nested delegation levels end innermost first. */
static void
test_codegen_trace_walker_break(void)
{
    assert_codegen_trace("trace_walker_break",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "ip 0\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "ip 1\n"
                         "@g2.3:yield inner k=1\n"
                         "@g1.3:yield outer k=1\n"
                         "c 1\n"
                         "ip 2\n"
                         "@g2.4:yield inner k=2\n"
                         "@g2.5:free inner why=break\n"
                         "@g1.4:yield outer k=2\n"
                         "c 100\n"
                         "@g1.5:done outer\n"
                         "@g1.6:free outer why=exhaust\n");
}

static void
test_codegen_trace_walker_return(void)
{
    assert_codegen_trace("trace_walker_return",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "ip 0\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "ip 1\n"
                         "@g2.3:yield inner k=1\n"
                         "@g1.3:yield outer k=1\n"
                         "c 1\n"
                         "ip 2\n"
                         "@g2.4:yield inner k=2\n"
                         "@g2.5:free inner why=return\n"
                         "@g1.4:done outer\n"
                         "@g1.5:free outer why=exhaust\n");
}

static void
test_codegen_trace_walker_reenter(void)
{
    assert_codegen_trace("trace_walker_reenter",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "@g2.3:yield inner k=1\n"
                         "@g2.4:free inner why=break\n"
                         "@g3.1:mint inner mode=lazy parent=1\n"
                         "@g3.2:yield inner k=0\n"
                         "@g1.3:yield outer k=1\n"
                         "c 10\n"
                         "@g3.3:yield inner k=1\n"
                         "@g3.4:free inner why=break\n"
                         "@g1.4:done outer\n"
                         "@g1.5:free outer why=exhaust\n");
}

static void
test_codegen_trace_walker_fail(void)
{
    assert_codegen_trace("trace_walker_fail",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "@g2.3:yield inner k=1\n"
                         "@g2.4:free inner why=fail\n"
                         "@g1.3:fail outer\n"
                         "@g1.4:free outer why=fail\n"
                         "bad 1\n");
}

static void
test_codegen_trace_walker_named_break(void)
{
    assert_codegen_trace("trace_walker_named_break",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "@g2.2:yield inner k=0\n"
                         "@g3.1:mint inner mode=lazy parent=1\n"
                         "@g3.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "@g3.3:yield inner k=1\n"
                         "@g3.4:free inner why=break\n"
                         "@g2.3:free inner why=break\n"
                         "@g1.3:yield outer k=1\n"
                         "c 99\n"
                         "@g1.4:done outer\n"
                         "@g1.5:free outer why=exhaust\n");
}

static void
test_codegen_trace_walker_nested_abandon(void)
{
    assert_codegen_trace("trace_walker_nested_abandon",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "@g2.2:yield inner k=0\n"
                         "@g3.1:mint inner mode=lazy parent=1\n"
                         "@g3.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "@g3.3:yield inner k=1\n"
                         "@g1.3:yield outer k=1\n"
                         "c 1\n"
                         "@g3.4:free inner why=break\n"
                         "@g2.3:free inner why=break\n"
                         "@g1.4:free outer why=break\n"
                         "after\n");
}

/* A fallible pull's own `!` and an eager collect's `!` (S0 re-review): the
 * enclosing lazy levels end with why=prop before the chain, and the collect
 * still writes its `fail` and `free`. */
static void
test_codegen_trace_pull_prop_outer(void)
{
    assert_codegen_trace("trace_pull_prop_outer",
                         "@g1.1:mint outerg mode=lazy parent=0\n"
                         "@g1.2:yield outerg k=0\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "@g2.2:yield g k=0\n"
                         "c 0 0\n"
                         "@g2.3:fail g\n"
                         "@g2.4:free g why=fail\n"
                         "@g1.3:free outerg why=prop\n"
                         "work defer\n"
                         "bad 1\n");
}

static void
test_codegen_trace_walker_pull_prop(void)
{
    assert_codegen_trace("trace_walker_pull_prop",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint plain mode=lazy parent=1\n"
                         "@g2.2:yield plain k=0\n"
                         "@g3.1:mint inner mode=lazy parent=1\n"
                         "@g3.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "@g3.3:fail inner\n"
                         "@g3.4:free inner why=fail\n"
                         "@g2.3:free plain why=prop\n"
                         "outer defer\n"
                         "@g1.3:fail outer\n"
                         "@g1.4:free outer why=fail\n"
                         "bad 1\n");
}

static void
test_codegen_trace_eager_prop(void)
{
    assert_codegen_trace("trace_eager_prop",
                         "@g1.1:mint g mode=eager parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "@g1.3:yield g k=1\n"
                         "@g1.4:fail g\n"
                         "@g1.5:free g why=fail\n"
                         "bad 2\n");
}

/* The depth cap's trace (§3.3): the 201st level is MINTED (bound before its
 * first pull, as on the VM's GEN_MAKE) and its pull is refused -- its own
 * `fault` and `free why=fault` -- then every puller faults in turn, innermost
 * first, down to the consumer's instance. Too long for a literal; the
 * refusal edge and the last line are pinned, the rest by both backends'
 * agreement. */
static void
test_codegen_trace_depth_cap(void)
{
    assert_codegen_trace_has("gen_lazy_delegate_depth_over_cap_faults",
                             "@g201.1:mint cd mode=lazy parent=200\n"
                             "@g201.2:fault cd\n"
                             "@g201.3:free cd why=fault\n"
                             "@g200.");
    assert_codegen_trace_has("gen_lazy_delegate_depth_over_cap_faults",
                             "@g1.203:free cd why=fault\n");
}

/* p04 (`t += f(x)!` in a lazy pull's consumer, a generator defer armed):
 * VM-only until gitea #655 lowered an augmented `!`; now the SAME merged
 * trace on both backends. */
static void
test_codegen_trace_prop_defer(void)
{
    assert_codegen_trace("trace_prop_defer", "@g1.1:mint g mode=lazy parent=0\n"
                                             "@g1.2:yield g k=0\n"
                                             "c 0\n"
                                             "@g1.3:yield g k=1\n"
                                             "c 1\n"
                                             "g defer\n"
                                             "@g1.4:free g why=prop\n"
                                             "work defer\n"
                                             "boom 1\n");
}

/* The VM-ONLY trace pins (§3.4): the shapes native declines (p12 a break
 * in a match arm; p19 a yield in a file `with`; p25 /
 * p26 a yield in a defer / errdefer body, F8; p28 a parking consumer, F9,
 * until gitea #636 lowered it) and
 * the one the checker rejects on both (p22: an empty trace). When a
 * widening changes a row, it moves to assert_codegen_trace; S8 turned p25 /
 * p26 into parse-error rows (below). */
/* THE GENERATOR CLOSE PINS (gitea #568 S4, DEC-568-1 (b); the cases' own
 * header is tests/lang_cases/codegen/25_gen_close.velo): an instance a
 * consumer abandons runs the defers and errdefers armed where it is
 * suspended, at the exit edge's GEN_FREE, between the consumer's last line
 * and the instance's `free`. Absolute on both backends: a planted "defers
 * skipped" on both (parity agrees with itself) fails every one. */
/* A `!` out of a lazy pull: the instance closes (errdefer, then defer:
 * LIFO, both run on abandonment, DEC-568-1 (i)) before its `free` and
 * before the consumer's own defer -- the sibling of
 * trace_prop_defer (`t += check(v)!`, native since gitea #655). */
static void
test_codegen_trace_close_prop(void)
{
    assert_codegen_trace("trace_close_prop", "@g1.1:mint g mode=lazy parent=0\n"
                                             "@g1.2:yield g k=0\n"
                                             "c 0\n"
                                             "@g1.3:yield g k=1\n"
                                             "c 1\n"
                                             "g errdefer\n"
                                             "g defer\n"
                                             "@g1.4:free g why=prop\n"
                                             "work defer\n"
                                             "boom 1\n");
}

/* Exit edges INSIDE a generator body: a `break` out of a delegation
 * loop and a bare `return` from one close the inner instance there (the
 * step walker's break arm and frame-ending edge); the outer's own defer
 * runs once, at its exhaustion. */
static void
test_codegen_trace_close_walker(void)
{
    assert_codegen_trace("trace_close_walker",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "@g2.3:yield inner k=1\n"
                         "@g1.3:yield outer k=1\n"
                         "c 1\n"
                         "@g2.4:yield inner k=2\n"
                         "inner defer a\n"
                         "@g2.5:free inner why=break\n"
                         "@g1.4:yield outer k=2\n"
                         "c 100\n"
                         "@g3.1:mint inner mode=lazy parent=1\n"
                         "@g3.2:yield inner k=0\n"
                         "@g1.5:yield outer k=3\n"
                         "c 10\n"
                         "@g3.3:yield inner k=1\n"
                         "inner defer b\n"
                         "@g3.4:free inner why=return\n"
                         "outer defer\n"
                         "@g1.6:done outer\n"
                         "@g1.7:free outer why=exhaust\n"
                         "after\n");
}

/* A `continue outer` through an inner lazy level leaves that level for
 * good: it closes (why=continue) on every pass; the outer level is not
 * abandoned and its defer runs once, at exhaustion. */
static void
test_codegen_trace_close_named_continue(void)
{
    assert_codegen_trace("trace_close_named_continue",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "@g2.2:yield g k=0\n"
                         "c 0 0\n"
                         "@g2.3:yield g k=1\n"
                         "c 0 1\n"
                         "defer b\n"
                         "@g2.4:free g why=continue\n"
                         "@g1.3:yield g k=1\n"
                         "@g3.1:mint g mode=lazy parent=0\n"
                         "@g3.2:yield g k=0\n"
                         "c 1 0\n"
                         "@g3.3:yield g k=1\n"
                         "c 1 1\n"
                         "defer b\n"
                         "@g3.4:free g why=continue\n"
                         "defer a\n"
                         "@g1.4:done g\n"
                         "@g1.5:free g why=exhaust\n"
                         "after\n");
}

/* A FAULT in the consumer body abandons the instance with NO close
 * (DEC-568-1 (iii)): `g defer` never prints. Pinned on the program's own
 * stream, not the trace: the VM's reaper writes a `free why=task-end` for
 * the straggler that native (no reaper) cannot, which only the backend
 * compare drops. */
static void
test_codegen_trace_close_fault_consumer(void)
{
    assert_codegen_out("trace_close_fault_consumer", "c 0 10\n"
                                                     "c 1 20\n");
}

/* A fault INSIDE a close-time defer wins (DEC-DC-4's analogue): the
 * instance's other defer is skipped, the fault is the consumer's,
 * positioned at the faulting defer statement, and the consumer's own armed
 * defer — still owed by its `return` edge — runs on that fault
 * (docs/defer-on-cancel-design.md §10). */
static void
test_codegen_trace_close_fault_in_defer(void)
{
    assert_codegen_trace("trace_close_fault_in_defer",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0\n"
                         "@g1.3:yield g k=1\n"
                         "c 1\n"
                         "@g1.4:free g why=return\n"
                         "work defer\n");
}

/* A close-time defer READS locals of every value class at its point --
 * str, int, float, struct, list, bool, enum -- each live at #1 only through
 * the armed-defer rule (every ordinary exit rewrites it first). A dropped
 * defer read is LOUD natively: the poison (DEC-568-5 (a)) traps a pointer
 * and corrupts a scalar; a bool is silent by design. */
static void
test_codegen_trace_close_reads(void)
{
    assert_codegen_trace("trace_close_reads",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 1\n"
                         "close hello 7 2.5 3 2 True Color.GREEN\n"
                         "@g1.3:free g why=break\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "@g2.2:yield g k=0\n"
                         "c 1\n"
                         "@g2.3:yield g k=1\n"
                         "c 2\n"
                         "close world 8 3.5 4 1 False Color.RED\n"
                         "@g2.4:free g why=break\n"
                         "@g3.1:mint g mode=lazy parent=0\n"
                         "@g3.2:yield g k=0\n"
                         "c 1\n"
                         "@g3.3:yield g k=1\n"
                         "c 2\n"
                         "close world 8 3.5 4 1 False Color.RED\n"
                         "@g3.4:done g\n"
                         "@g3.5:free g why=exhaust\n");
}

/* A generator METHOD's close reads `self` at its point. */
static void
test_codegen_trace_close_method(void)
{
    assert_codegen_trace("trace_close_method",
                         "@g1.1:mint Box.ticks mode=lazy parent=0\n"
                         "@g1.2:yield Box.ticks k=0\n"
                         "c 0\n"
                         "@g1.3:yield Box.ticks k=1\n"
                         "c 1\n"
                         "@g1.4:yield Box.ticks k=2\n"
                         "c 2\n"
                         "close bx 4\n"
                         "@g1.5:free Box.ticks why=break\n");
}

/* The close runs only what is ARMED at the point, LIFO: a branch's and
 * an iteration's block defers before the body-level one; a defer whose
 * block already exited is not on the row. */
static void
test_codegen_trace_close_block_defers(void)
{
    assert_codegen_trace("trace_close_block_defers",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0\n"
                         "iter 0\n"
                         "@g1.3:yield g k=1\n"
                         "c 10\n"
                         "branch 1\n"
                         "iter 1\n"
                         "outer\n"
                         "@g1.4:free g why=break\n"
                         "--\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "@g2.2:yield g k=0\n"
                         "c 0\n"
                         "iter 0\n"
                         "@g2.3:yield g k=1\n"
                         "c 10\n"
                         "branch 1\n"
                         "@g2.4:yield g k=2\n"
                         "c 1\n"
                         "iter 1\n"
                         "outer\n"
                         "@g2.5:free g why=break\n");
}

/* The close sits at the edge's GEN_FREE: on a `break` AFTER the defers
 * the edge runs inside the loop (the loop body's `body defer`), before
 * those of the scopes outside it; on a frame-ending `return` BEFORE every
 * consumer defer (the VM emits its GEN_FREEs before the value and the
 * chain). The same on both backends (docs/generators-design.md §4.5). */
static void
test_codegen_trace_close_consumer_defer(void)
{
    assert_codegen_trace("trace_close_consumer_defer",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "body defer 0\n"
                         "@g1.3:yield g k=1\n"
                         "body defer 1\n"
                         "g defer\n"
                         "@g1.4:free g why=break\n"
                         "brk defer\n"
                         "b 0\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "@g2.2:yield g k=0\n"
                         "body defer 0\n"
                         "@g2.3:yield g k=1\n"
                         "g defer\n"
                         "@g2.4:free g why=return\n"
                         "body defer 1\n"
                         "ret defer\n"
                         "r 1\n");
}

/* THE VM GENERATOR RECORD PINS (gitea #568 S6, DEC-568-4 (b); the cases'
 * own header is tests/lang_cases/codegen/26_gen_record.velo): a suspended
 * VM instance is a record each pull pushes as a frame onto the consumer's
 * vm_state. Absolute on both backends, so a VM mover that drops a slot, a
 * cell's HI half or a stamp, or a free list that hands out a stale record,
 * is a wrong line (or, for a stamp, the Debug lane's abort). */
/* Two-slot cells: a sum parameter (the mint's copy), a sum local rebound
 * across yields (the frame block), a sum element (the pull's push). */
static void
test_codegen_gen_record_cells(void)
{
    assert_codegen_out("gen_record_cells",
                       "a 12\na 4\na 27\na 25\na 12\nt 80\n");
}

/* Three enclosing loops' cursors (range, list, str) spilled at the yield
 * and restored at each resume. */
static void
test_codegen_gen_record_cursors(void)
{
    assert_codegen_out("gen_record_cursors", "k 5 31\nk 10 121\nt 852 12\n");
}

/* A 120-level chain: a pull grows the consumer's operand stack and frame
 * array beneath levels that cache pointers into them. */
static void
test_codegen_gen_record_deep(void)
{
    assert_codegen_out("gen_record_deep", "t 1728 384 486\n");
}

/* Eager collects (a flat generator and a method) run from inside a
 * generator body: a nested run on the same vm_state between yields. */
static void
test_codegen_gen_record_eager_inside(void)
{
    assert_codegen_out("gen_record_eager_inside", "v 101\nv 213\nv 325\n");
}

/* Records released mid-stream and re-minted off the free list while
 * siblings of the same generator are held. */
static void
test_codegen_gen_record_reuse(void)
{
    assert_codegen_out("gen_record_reuse",
                       "a 1 999\na 2 2907\na 3 5724\nt 5724\n");
}

/* S4's close over the record: the armed defer reads a sum local and a
 * counter from the record's frame block, after its child's close. */
static void
test_codegen_gen_record_close_cells(void)
{
    assert_codegen_out("gen_record_close_cells",
                       "c 0\nc 1\nc 2\ninner defer 5\n"
                       "outer defer square 9 3\nafter\n");
}

static void
test_codegen_trace_vm_match_arm_break(void)
{
    /* A sum match in a generator lowers natively too (gitea #311): the same
     * trace on both backends. */
    assert_codegen_trace("trace_vm_match_arm_break",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 1\n"
                         "@g1.3:yield g k=1\n"
                         "c 20\n"
                         "g end\n"
                         "@g1.4:done g\n"
                         "@g1.5:free g why=exhaust\n");
}

static void
test_codegen_trace_vm_yield_in_with(void)
{
    assert_codegen_trace_vm("trace_vm_yield_in_with",
                            "@g1.1:mint g mode=lazy parent=0\n"
                            "p 0\n"
                            "@g1.2:yield g k=0\n"
                            "c 0\n"
                            "p 1\n"
                            "@g1.3:yield g k=1\n"
                            "c 1\n"
                            "@g1.4:free g why=break\n",
                            VELO_SUCCESS);
    (void)remove("trace_vm_yield_in_with.txt");
}

static void
test_codegen_trace_vm_sleep_in_gen(void)
{
    assert_codegen_trace_vm("trace_vm_sleep_in_gen", "", VELO_ERROR_LANG_TYPE);
}

/* p25 / p26 (F8) were VM-only streams until DEC-568-10 (a) (gitea #568 S8):
 * a `yield` inside a `defer` / `errdefer` body is now a PARSE error, so the
 * S0 rows are re-pinned here as parse-error rows over the same cases -- the
 * program reaches neither backend, and the diagnostic is pinned by text and
 * line (the yield's own, not the defer's). */
static void
assert_codegen_case_parse_error(const char *name, uint32_t line,
                                const char *want)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_parse_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_UNEXPECTED,
                                  velo_parse(&toks, &prog, &diag), name);
    TEST_ASSERT_NULL_MESSAGE(prog, name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(line, diag.error_line, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.error_msg, want), diag.error_msg);
    velo_token_list_destroy(&toks);
    free(src);
}

static void
test_codegen_trace_vm_yield_in_defer(void)
{
    assert_codegen_case_parse_error("trace_vm_yield_in_defer", 5,
                                    "'yield' inside a defer body");
}

static void
test_codegen_trace_vm_yield_after_nested_defer_in_defer(void)
{
    assert_codegen_case_parse_error(
        "trace_vm_yield_after_nested_defer_in_defer", 8,
        "'yield' inside a defer body");
}

static void
test_codegen_trace_vm_yield_in_errdefer(void)
{
    assert_codegen_case_parse_error("trace_vm_yield_in_errdefer", 14,
                                    "'yield' inside a defer body");
}

/* p28 (F9): a lazy pull whose consumer parks -- VM-only until gitea #636
 * held the instance in the task frame; now both backends, the row moved
 * from assert_codegen_trace_vm as that helper's doc says it would. */
static void
test_codegen_trace_pull_consumer_parks(void)
{
    assert_codegen_trace("trace_pull_consumer_parks",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "p 0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0\n"
                         "p 1\n"
                         "@g1.3:yield g k=1\n"
                         "c 1\n"
                         "p 2\n"
                         "@g1.4:yield g k=2\n"
                         "c 2\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n");
}

/* THE PARKING CONSUMER PINS (gitea #636, F9 of docs/generators-design.md):
 * `for v in g(...)` whose body parks -- the instance held by the task frame
 * across the park (emit_async_lazy_for). ABSOLUTE on both backends under
 * --trace-gen (the laziness oracle: the generator's lines interleave with
 * the consumer's, so an eager lowering on both fails), and a plain-mode
 * twin for the edge shapes (the shipped C carries no trace hooks). The
 * cases' own header is tests/lang_cases/codegen/39_gen_parking_consumer.velo.
 */
/* a `recv` per element: the producer's values pair with the lazily pulled ones.
 */
static void
test_codegen_lazy_park_recv(void)
{
    assert_codegen_trace("lazy_park_recv", "@g1.1:mint g mode=lazy parent=0\n"
                                           "p 0\n"
                                           "@g1.2:yield g k=0\n"
                                           "c 0 100\n"
                                           "p 1\n"
                                           "@g1.3:yield g k=1\n"
                                           "c 10 101\n"
                                           "p 2\n"
                                           "@g1.4:yield g k=2\n"
                                           "c 20 102\n"
                                           "@g1.5:done g\n"
                                           "@g1.6:free g why=exhaust\n"
                                           "t 333\n");
}

/* a spawn + `await` per element inside a `with Domain()`. */
static void
test_codegen_lazy_park_await(void)
{
    assert_codegen_trace("lazy_park_await", "@g1.1:mint g mode=lazy parent=0\n"
                                            "p 0\n"
                                            "@g1.2:yield g k=0\n"
                                            "c 0 0\n"
                                            "p 1\n"
                                            "@g1.3:yield g k=1\n"
                                            "c 1 1\n"
                                            "p 2\n"
                                            "@g1.4:yield g k=2\n"
                                            "c 2 4\n"
                                            "p 3\n"
                                            "@g1.5:yield g k=3\n"
                                            "c 3 9\n"
                                            "@g1.6:done g\n"
                                            "@g1.7:free g why=exhaust\n"
                                            "t 14\n");
}

/* an early `break` after a park closes the instance (its defer) before its
 * `free`. */
static void
test_codegen_lazy_park_break(void)
{
    assert_codegen_trace("lazy_park_break", "@g1.1:mint g mode=lazy parent=0\n"
                                            "p 0\n"
                                            "@g1.2:yield g k=0\n"
                                            "c 0\n"
                                            "p 1\n"
                                            "@g1.3:yield g k=1\n"
                                            "c 1\n"
                                            "p 2\n"
                                            "@g1.4:yield g k=2\n"
                                            "g defer\n"
                                            "@g1.5:free g why=break\n"
                                            "after\n");
}

static void
test_codegen_lazy_park_break_plain(void)
{
    assert_codegen_out("lazy_park_break", "p 0\n"
                                          "c 0\n"
                                          "p 1\n"
                                          "c 1\n"
                                          "p 2\n"
                                          "g defer\n"
                                          "after\n");
}

/* a `return` from the parking body closes the instance before the consumer's
 * own defer and the value. */
static void
test_codegen_lazy_park_return(void)
{
    assert_codegen_trace("lazy_park_return", "@g1.1:mint g mode=lazy parent=0\n"
                                             "p 0\n"
                                             "@g1.2:yield g k=0\n"
                                             "c 0\n"
                                             "p 1\n"
                                             "@g1.3:yield g k=1\n"
                                             "c 1\n"
                                             "p 2\n"
                                             "@g1.4:yield g k=2\n"
                                             "c 2\n"
                                             "p 3\n"
                                             "@g1.5:yield g k=3\n"
                                             "g defer\n"
                                             "@g1.6:free g why=return\n"
                                             "work defer\n"
                                             "r 21\n");
}

static void
test_codegen_lazy_park_return_plain(void)
{
    assert_codegen_out("lazy_park_return", "p 0\n"
                                           "c 0\n"
                                           "p 1\n"
                                           "c 1\n"
                                           "p 2\n"
                                           "c 2\n"
                                           "p 3\n"
                                           "g defer\n"
                                           "work defer\n"
                                           "r 21\n");
}

/* a fault inside the generator on a pull after a park: the instance ends
 * `fault`. */
static void
test_codegen_lazy_park_fault(void)
{
    assert_codegen_trace("lazy_park_fault", "@g1.1:mint g mode=lazy parent=0\n"
                                            "p 0\n"
                                            "@g1.2:yield g k=0\n"
                                            "c 5\n"
                                            "p 1\n"
                                            "@g1.3:yield g k=1\n"
                                            "c 10\n"
                                            "p 2\n"
                                            "@g1.4:fault g\n"
                                            "@g1.5:free g why=fault\n");
}

static void
test_codegen_lazy_park_fault_plain(void)
{
    assert_codegen_out("lazy_park_fault", "p 0\n"
                                          "c 5\n"
                                          "p 1\n"
                                          "c 10\n"
                                          "p 2\n");
}

/* a fallible generator fails mid-stream: the `!` propagates after the
 * consumer's defer, the instance `fail`s. */
static void
test_codegen_lazy_park_fail(void)
{
    assert_codegen_trace("lazy_park_fail", "@g1.1:mint g mode=lazy parent=0\n"
                                           "p 0\n"
                                           "@g1.2:yield g k=0\n"
                                           "c 0\n"
                                           "p 1\n"
                                           "@g1.3:yield g k=1\n"
                                           "c 1\n"
                                           "@g1.4:fail g\n"
                                           "@g1.5:free g why=fail\n"
                                           "work defer\n"
                                           "bad 2\n");
}

static void
test_codegen_lazy_park_fail_plain(void)
{
    assert_codegen_out("lazy_park_fail", "p 0\n"
                                         "c 0\n"
                                         "p 1\n"
                                         "c 1\n"
                                         "work defer\n"
                                         "bad 2\n");
}

/* nested parking pulls: a fresh inner instance per outer element, interleaved.
 */
static void
test_codegen_lazy_park_nested(void)
{
    assert_codegen_trace("lazy_park_nested", "@g1.1:mint g mode=lazy parent=0\n"
                                             "gp 0\n"
                                             "@g1.2:yield g k=0\n"
                                             "@g2.1:mint h mode=lazy parent=0\n"
                                             "hp 0\n"
                                             "@g2.2:yield h k=0\n"
                                             "c 0 h0\n"
                                             "hp 1\n"
                                             "@g2.3:yield h k=1\n"
                                             "c 0 h1\n"
                                             "@g2.4:done h\n"
                                             "@g2.5:free h why=exhaust\n"
                                             "end 0\n"
                                             "gp 1\n"
                                             "@g1.3:yield g k=1\n"
                                             "@g3.1:mint h mode=lazy parent=0\n"
                                             "hp 0\n"
                                             "@g3.2:yield h k=0\n"
                                             "c 1 h0\n"
                                             "hp 1\n"
                                             "@g3.3:yield h k=1\n"
                                             "c 1 h1\n"
                                             "@g3.4:done h\n"
                                             "@g3.5:free h why=exhaust\n"
                                             "end 1\n"
                                             "@g1.4:done g\n"
                                             "@g1.5:free g why=exhaust\n");
}

static void
test_codegen_lazy_park_nested_plain(void)
{
    assert_codegen_out("lazy_park_nested", "gp 0\n"
                                           "hp 0\n"
                                           "c 0 h0\n"
                                           "hp 1\n"
                                           "c 0 h1\n"
                                           "end 0\n"
                                           "gp 1\n"
                                           "hp 0\n"
                                           "c 1 h0\n"
                                           "hp 1\n"
                                           "c 1 h1\n"
                                           "end 1\n");
}

/* Cancelled while parked inside the body: the consumer's defer runs, the
 * instance gets no close (DEC-568-1 (iii): `g defer` never prints). Pinned
 * on the program's own stream, not the trace -- the
 * trace_close_fault_consumer precedent: the VM's reaper writes a `free
 * why=task-end` for the straggler that native (no reaper) cannot. */
/* Struct, sum and tuple elements held in the frame's loop variable across a
 * park (by-value cells and arena pointers alike). */
static void
test_codegen_lazy_park_elements(void)
{
    assert_codegen_out("lazy_park_elements", "0 y0\n"
                                             "1 y1\n"
                                             "A 0\n"
                                             "B b1\n"
                                             "A 2\n"
                                             "[0, \"t0\"]\n"
                                             "[1, \"t1\"]\n");
}

static void
test_codegen_lazy_park_cancel_plain(void)
{
    assert_codegen_out("lazy_park_cancel", "p 0\n"
                                           "c 0\n"
                                           "p 1\n"
                                           "c 1\n"
                                           "kid defer\n"
                                           "main after\n");
}

/* a `return` leaving a `with Domain()` from the body (the walker's RETURN arm):
 * the close before the join. */
static void
test_codegen_lazy_park_domain_return(void)
{
    assert_codegen_trace("lazy_park_domain_return",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "p 0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0 0\n"
                         "p 1\n"
                         "@g1.3:yield g k=1\n"
                         "c 1 1\n"
                         "p 2\n"
                         "@g1.4:yield g k=2\n"
                         "c 2 4\n"
                         "g defer\n"
                         "@g1.5:free g why=return\n"
                         "r 4\n");
}

/* a root `!` leaving a `with Domain()` from the body: errdefer, defer, `free
 * why=prop`, then the consumer's defer. */
static void
test_codegen_lazy_park_domain_prop(void)
{
    assert_codegen_trace("lazy_park_domain_prop",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0 0\n"
                         "@g1.3:yield g k=1\n"
                         "c 1 1\n"
                         "@g1.4:yield g k=2\n"
                         "g errdefer\n"
                         "g defer\n"
                         "@g1.5:free g why=prop\n"
                         "work defer\n"
                         "boom 2\n");
}

static void
test_codegen_lazy_park_domain_prop_plain(void)
{
    assert_codegen_out("lazy_park_domain_prop", "c 0 0\n"
                                                "c 1 1\n"
                                                "g errdefer\n"
                                                "g defer\n"
                                                "work defer\n"
                                                "boom 2\n");
}

/* a named `break` from the body crosses the lazy level to the outer loop: the
 * inner instance closes. */
static void
test_codegen_lazy_park_named_break(void)
{
    assert_codegen_trace("lazy_park_named_break",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0 0\n"
                         "@g1.3:yield g k=1\n"
                         "c 0 1\n"
                         "@g1.4:yield g k=2\n"
                         "c 0 2\n"
                         "@g1.5:yield g k=3\n"
                         "c 0 3\n"
                         "g defer\n"
                         "@g1.6:done g\n"
                         "@g1.7:free g why=exhaust\n"
                         "end 0\n"
                         "@g2.1:mint g mode=lazy parent=0\n"
                         "@g2.2:yield g k=0\n"
                         "c 1 0\n"
                         "@g2.3:yield g k=1\n"
                         "c 1 1\n"
                         "@g2.4:yield g k=2\n"
                         "g defer\n"
                         "@g2.5:free g why=break\n"
                         "after\n");
}

/* a method generator pulled by an async method that parks. */
static void
test_codegen_lazy_park_method(void)
{
    assert_codegen_trace("lazy_park_method",
                         "@g1.1:mint Box.ticks mode=lazy parent=0\n"
                         "tick 0\n"
                         "@g1.2:yield Box.ticks k=0\n"
                         "tick 1\n"
                         "@g1.3:yield Box.ticks k=1\n"
                         "tick 2\n"
                         "@g1.4:yield Box.ticks k=2\n"
                         "@g1.5:done Box.ticks\n"
                         "@g1.6:free Box.ticks why=exhaust\n"
                         "9\n");
}

/* a delegating generator under a parking consumer. */
static void
test_codegen_lazy_park_delegate(void)
{
    assert_codegen_trace("lazy_park_delegate",
                         "@g1.1:mint outer mode=lazy parent=0\n"
                         "@g2.1:mint inner mode=lazy parent=1\n"
                         "ip 0\n"
                         "@g2.2:yield inner k=0\n"
                         "@g1.2:yield outer k=0\n"
                         "c 0\n"
                         "ip 1\n"
                         "@g2.3:yield inner k=1\n"
                         "@g1.3:yield outer k=1\n"
                         "c 2\n"
                         "ip 2\n"
                         "@g2.4:yield inner k=2\n"
                         "@g1.4:yield outer k=2\n"
                         "c 4\n"
                         "@g2.5:done inner\n"
                         "@g2.6:free inner why=exhaust\n"
                         "@g1.5:yield outer k=3\n"
                         "c 99\n"
                         "@g1.6:done outer\n"
                         "@g1.7:free outer why=exhaust\n");
}

/* a `select` per element. */
static void
test_codegen_lazy_park_select(void)
{
    assert_codegen_trace("lazy_park_select", "@g1.1:mint g mode=lazy parent=0\n"
                                             "@g1.2:yield g k=0\n"
                                             "got 0 0\n"
                                             "@g1.3:yield g k=1\n"
                                             "got 1 1\n"
                                             "@g1.4:yield g k=2\n"
                                             "got 2 4\n"
                                             "@g1.5:done g\n"
                                             "@g1.6:free g why=exhaust\n");
}

/* the pull nested in an `if`, a `coop` loop in its body. */
static void
test_codegen_lazy_park_coop_in_body(void)
{
    assert_codegen_trace("lazy_park_coop_in_body",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "c 0 0\n"
                         "@g1.3:yield g k=1\n"
                         "c 1 1\n"
                         "@g1.4:yield g k=2\n"
                         "c 2 4\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n"
                         "t 4\n");
}

/* the body parks only through a sync call to a parking task. */
static void
test_codegen_lazy_park_sync_call(void)
{
    assert_codegen_trace("lazy_park_sync_call",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "p 0\n"
                         "@g1.2:yield g k=0\n"
                         "c 1\n"
                         "p 1\n"
                         "@g1.3:yield g k=1\n"
                         "c 2\n"
                         "p 2\n"
                         "@g1.4:yield g k=2\n"
                         "c 3\n"
                         "@g1.5:done g\n"
                         "@g1.6:free g why=exhaust\n");
}

/* a `continue` after a park; str elements held across parks. */
static void
test_codegen_lazy_park_continue(void)
{
    assert_codegen_trace("lazy_park_continue",
                         "@g1.1:mint g mode=lazy parent=0\n"
                         "@g1.2:yield g k=0\n"
                         "@g1.3:yield g k=1\n"
                         "@g1.4:yield g k=2\n"
                         "@g1.5:yield g k=3\n"
                         "@g1.6:yield g k=4\n"
                         "@g1.7:done g\n"
                         "@g1.8:free g why=exhaust\n"
                         "[\"s0\", \"s1\", \"s3\", \"s4\"]\n");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    /* THE VM ORACLE RUNS IN THIS PROCESS, so this process must have the SAME
     * SIGPIPE disposition the compiled side's driver does. The whole argument
     * -- and the case that measured it -- lives on velo_test_ignore_sigpipe
     * itself. */
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_codegen_trace_basic);
    RUN_TEST(test_codegen_trace_break_defer);
    RUN_TEST(test_codegen_trace_return_defer);
    RUN_TEST(test_codegen_trace_delegate_break);
    RUN_TEST(test_codegen_trace_fault_mid);
    RUN_TEST(test_codegen_trace_yield_value_faults);
    RUN_TEST(test_codegen_trace_fail_mid);
    RUN_TEST(test_codegen_trace_none_receiver);
    RUN_TEST(test_codegen_trace_none_receiver_delegated);
    RUN_TEST(test_codegen_trace_generic);
    RUN_TEST(test_codegen_trace_gen_named_trace);
    RUN_TEST(test_codegen_trace_depth);
    RUN_TEST(test_codegen_trace_nested_named);
    RUN_TEST(test_codegen_trace_eager_vs_lazy);
    RUN_TEST(test_codegen_trace_live_locals);
    RUN_TEST(test_codegen_trace_struct_elems);
    RUN_TEST(test_codegen_trace_infinite);
    RUN_TEST(test_codegen_trace_method_self);
    RUN_TEST(test_codegen_trace_spawned);
    RUN_TEST(test_codegen_trace_mem_chain);
    RUN_TEST(test_codegen_trace_continue_defer);
    RUN_TEST(test_codegen_trace_gen_in_gen_arg);
    RUN_TEST(test_codegen_trace_none_receiver_eager);
    RUN_TEST(test_codegen_trace_depth_cap);
    RUN_TEST(test_codegen_trace_pull_prop_outer);
    RUN_TEST(test_codegen_trace_walker_pull_prop);
    RUN_TEST(test_codegen_trace_eager_prop);
    RUN_TEST(test_codegen_trace_walker_break);
    RUN_TEST(test_codegen_trace_walker_return);
    RUN_TEST(test_codegen_trace_walker_reenter);
    RUN_TEST(test_codegen_trace_walker_fail);
    RUN_TEST(test_codegen_trace_walker_named_break);
    RUN_TEST(test_codegen_trace_walker_nested_abandon);
    RUN_TEST(test_codegen_trace_close_prop);
    RUN_TEST(test_codegen_trace_close_walker);
    RUN_TEST(test_codegen_trace_close_named_continue);
    RUN_TEST(test_codegen_trace_close_fault_consumer);
    RUN_TEST(test_codegen_trace_close_fault_in_defer);
    RUN_TEST(test_codegen_trace_close_reads);
    RUN_TEST(test_codegen_trace_close_method);
    RUN_TEST(test_codegen_trace_close_block_defers);
    RUN_TEST(test_codegen_trace_close_consumer_defer);
    RUN_TEST(test_codegen_gen_record_cells);
    RUN_TEST(test_codegen_gen_record_cursors);
    RUN_TEST(test_codegen_gen_record_deep);
    RUN_TEST(test_codegen_gen_record_eager_inside);
    RUN_TEST(test_codegen_gen_record_reuse);
    RUN_TEST(test_codegen_gen_record_close_cells);
    RUN_TEST(test_codegen_trace_prop_defer);
    RUN_TEST(test_codegen_trace_vm_match_arm_break);
    RUN_TEST(test_codegen_trace_vm_yield_in_with);
    RUN_TEST(test_codegen_trace_vm_sleep_in_gen);
    RUN_TEST(test_codegen_trace_vm_yield_in_defer);
    RUN_TEST(test_codegen_trace_vm_yield_in_errdefer);
    RUN_TEST(test_codegen_trace_vm_yield_after_nested_defer_in_defer);
    RUN_TEST(test_codegen_trace_pull_consumer_parks);
    RUN_TEST(test_codegen_lazy_park_recv);
    RUN_TEST(test_codegen_lazy_park_await);
    RUN_TEST(test_codegen_lazy_park_break);
    RUN_TEST(test_codegen_lazy_park_break_plain);
    RUN_TEST(test_codegen_lazy_park_return);
    RUN_TEST(test_codegen_lazy_park_return_plain);
    RUN_TEST(test_codegen_lazy_park_fault);
    RUN_TEST(test_codegen_lazy_park_fault_plain);
    RUN_TEST(test_codegen_lazy_park_fail);
    RUN_TEST(test_codegen_lazy_park_fail_plain);
    RUN_TEST(test_codegen_lazy_park_nested);
    RUN_TEST(test_codegen_lazy_park_nested_plain);
    RUN_TEST(test_codegen_lazy_park_cancel_plain);
    RUN_TEST(test_codegen_lazy_park_elements);
    RUN_TEST(test_codegen_lazy_park_domain_return);
    RUN_TEST(test_codegen_lazy_park_domain_prop);
    RUN_TEST(test_codegen_lazy_park_domain_prop_plain);
    RUN_TEST(test_codegen_lazy_park_named_break);
    RUN_TEST(test_codegen_lazy_park_method);
    RUN_TEST(test_codegen_lazy_park_delegate);
    RUN_TEST(test_codegen_lazy_park_select);
    RUN_TEST(test_codegen_lazy_park_coop_in_body);
    RUN_TEST(test_codegen_lazy_park_sync_call);
    RUN_TEST(test_codegen_lazy_park_continue);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
