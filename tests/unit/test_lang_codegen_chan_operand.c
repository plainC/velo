/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_chan_operand.c
 * @brief A channel park whose channel is read out of a container, on both
 *        backends (gitea #1451, tests/lang_cases/codegen/99_chan_operand.velo),
 *        a deferred channel close in a parking task (gitea #1332,
 *        126_defer_close_park.velo; a bounded send nested in a branch, a
 *        loop or a select arm there, 133_nested_send_park.velo), and a
 *        deferred send or reply there (gitea #1624,
 *        130_defer_send_reply_park.velo), and a called task or
 *        method that answers or takes a request-channel call (gitea #1638,
 *        131_reply_in_callee.velo), and a struct `__str__` that answers
 *        one, rendered implicitly (gitea #1645, #1800).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. The C backend evaluates such an operand once, into a temp
 * ahead of the park (codegen_park_hoist.c); before that every case declined.
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Under the chan-cap latch (every send parks): a List or Dict read as the
 * channel of a send, a recv, a match subject and a for-over-channel, in a
 * task body, if/while/for, a match arm, a struct method, a spawned child, a
 * Domain body and a select arm. */
void
test_chan_operand_bounded(void)
{
    assert_codegen_out("chan_operand_bounded",
                       "33\n7 8\nthree 33\n41\n21 42\nsel 5\ndrain 1\n"
                       "drain 2\n");
}

/* An unbounded program: a by-reference element received from a Dict value
 * and a List element, in a task body, a spawned child and a for over a
 * channel read out of a List. */
void
test_chan_operand_byref(void)
{
    assert_codegen_out("chan_operand_byref", "world\n5\nx\nyz\n");
}

/* The operand's own fault (an index out of range) comes before any channel
 * call, and nothing after it runs. */
void
test_chan_operand_index_fault(void)
{
    assert_codegen_out("chan_operand_index_fault", "pre 1\n");
}

/* `for v in bx.ch` reads the field once, at loop entry, as the VM does: a
 * body that rebinds the field keeps draining the first channel. */
void
test_chan_operand_field_for_rebind(void)
{
    assert_codegen_out("chan_operand_field_for_rebind", "1\n2\nend\n");
}

/* A call-valued channel runs once, before the value; a missing Dict key
 * faults before the value runs. */
void
test_chan_operand_call_order(void)
{
    assert_codegen_out("chan_operand_call_order", "pick 0\nval 4\npick 0\n4\n");
}

/* A by-reference send through a call-valued channel in a Domain body under
 * the chan-cap latch. */
void
test_chan_operand_call_byref_domain(void)
{
    assert_codegen_out("chan_operand_call_byref_domain", "pick\n6\n");
}

/* Gitea #1332: a `defer:` that closes a channel, in a task that parks,
 * lowers natively in every block context (126_defer_close_park.velo).
 * Absolute stdout, so a shared wrong answer still fails. */
static void
test_defer_close_park(void)
{
    assert_codegen_out("defer_close_park_send", "1\n2\n3\n10\n11\n6\n");
    assert_codegen_out("defer_close_park_contexts", "1\n13\n46\n303\n");
    assert_codegen_out("defer_close_park_method_domain", "765\n");
}

/* Gitea #1332: a bounded send nested in an if/elif/else, a while, a for and a
 * select arm of a task that closes its channel in a `defer:` or `errdefer:`
 * (133_nested_send_park.velo). Absolute stdout. */
static void
test_nested_send_park(void)
{
    assert_codegen_out("nested_send_park_branches", "7 1521\n");
    assert_codegen_out("nested_send_park_select_arm", "arm exit\n6 15\n1 -1\n");
    assert_codegen_out("nested_send_park_errdefer", "2003\n70015\n70500\n");
}

/* Gitea #1624: a `defer:` / `errdefer:` that sends on an unbounded channel or
 * replies to a request, in a task that parks, lowers natively in every block
 * context (130_defer_send_reply_park.velo). Absolute stdout. */
static void
test_defer_send_reply_park(void)
{
    assert_codegen_out("defer_send_park_contexts", "1412\n56\n327\n21\n76\n");
    assert_codegen_out("defer_reply_park_contexts",
                       "30 5 7 9 11\n101\n2\n-8\nbad 3\n");
    assert_codegen_out("defer_reply_sync_block",
                       "in if\n30 5 10 11 107\n101\n7\nleaving\n-8\nbad 3\n"
                       "11 24 35 13\n25\n");
}

/* Gitea #1638: a called task or method that answers or takes a
 * request-channel call works on its caller's owed replies, as a VM frame does
 * (131_reply_in_callee.velo). Absolute stdout. */
static void
test_reply_in_callee_contexts(void)
{
    assert_codegen_out("reply_in_callee_contexts",
                       "11\n102 203 304 405\n106\n2007\nserved 8\n1008\n"
                       "142\n");
}

/* The same through protocol dispatch (gitea #1638). */
static void
test_reply_in_callee_protocol(void)
{
    assert_codegen_out("reply_in_callee_protocol", "tags 5\n15 33 36\n");
}

/* A called callee still owing the reply when its caller is cancelled or its
 * caller's deadline fires (gitea #1638): the asks fail on both backends, with
 * no hang and nothing freed twice. */
static void
test_reply_in_callee_cancelled(void)
{
    assert_codegen_out("reply_in_callee_cancelled",
                       "after cancel\nafter deadline\n");
}

/* Gitea #1645 / #1800: a struct `__str__` that answers a request-channel
 * call keeps its run_fn for an explicit call and gets a plain render symbol
 * whose reply is the no-call-owed fault (a render owes nothing on the VM
 * either). An f-string, str(), print(), a List element, a sum variant and a
 * derived `__str__`'s field render natively; the reply is not reached. */
static void
test_reply_in_str_fstring(void)
{
    assert_codegen_value("reply_in_str_fstring", 6);
}

static void
test_reply_in_str_str(void)
{
    assert_codegen_value("reply_in_str_str", 3);
}

static void
test_reply_in_str_print(void)
{
    assert_codegen_out("reply_in_str_print", "box\n");
}

static void
test_reply_in_str_list(void)
{
    assert_codegen_out("reply_in_str_list", "[box]\n");
}

static void
test_reply_in_str_sum(void)
{
    assert_codegen_out("reply_in_str_sum", "box\n");
}

static void
test_reply_in_str_derived(void)
{
    assert_codegen_out("reply_in_str_derived", "Outer(box)\n");
}

/* The plain render symbol is sync-allocated: a comprehension rebind the
 * allocator cannot name declines the program. */
static void
test_reply_in_str_rebind_declines(void)
{
    assert_codegen_gate_declines("reply_in_str_comprehension_rebind_declines",
                                 2);
}

/* A reply reached by a render faults on both backends at its own line, with
 * or without a call owed by the rendering task; an explicit `__str__()` call
 * answers. */
static void
test_reply_in_str_reached(void)
{
    assert_fault_position_msg("reply_in_str_render_faults",
                              "reply(self.inbox, self.req + 1)",
                              "reply() with no call owed on this channel");
    assert_codegen_out("reply_in_str_render_owed", "took 41\nafter\n");
    assert_codegen_out("reply_in_str_explicit_call", "42\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_chan_operand_bounded);
    RUN_TEST(test_chan_operand_byref);
    RUN_TEST(test_chan_operand_index_fault);
    RUN_TEST(test_chan_operand_field_for_rebind);
    RUN_TEST(test_chan_operand_call_order);
    RUN_TEST(test_chan_operand_call_byref_domain);
    RUN_TEST(test_defer_close_park);
    RUN_TEST(test_nested_send_park);
    RUN_TEST(test_defer_send_reply_park);
    RUN_TEST(test_reply_in_callee_contexts);
    RUN_TEST(test_reply_in_callee_protocol);
    RUN_TEST(test_reply_in_callee_cancelled);
    RUN_TEST(test_reply_in_str_fstring);
    RUN_TEST(test_reply_in_str_str);
    RUN_TEST(test_reply_in_str_print);
    RUN_TEST(test_reply_in_str_list);
    RUN_TEST(test_reply_in_str_sum);
    RUN_TEST(test_reply_in_str_derived);
    RUN_TEST(test_reply_in_str_reached);
    RUN_TEST(test_reply_in_str_rebind_declines);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
