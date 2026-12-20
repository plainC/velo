/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_pysmall.c
 * @brief The small Python-compatibility operators and statements (gitea
 *        #1272 and kin): both backends agree and print the ABSOLUTE text
 *        below (tests/lang_cases/codegen/83_pysmall.velo spells each case),
 *        the shapes lowered through a front-end rewrite
 *        (94_lowering_rewrites.velo), the order call arguments
 *        evaluate in (95_arg_order.velo), the order a store evaluates
 *        in (110_assign_order.velo), destructuring and chained
 *        stores (100_pyunpack.velo), keyword construction of a struct
 *        (103_pykwctor.velo), the class surface (106_pyclass.velo), a
 *        parking call nested in an expression (42_park_hoist.velo), and a
 *        constructor argument or a nested `!` the hoist binds
 *        (128_anf_ctor_tryprop.velo), and a parking call bound to a name
 *        of a wider type (163_park_bind_converts.velo). The files the
 *        native park hoist lowers are here so its ASan case
 *        (asan_park_hoist) runs one small binary.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/value.h"
#include "velo/types.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Float `%` takes the divisor's sign; a zero divisor faults; `%=` too. */
void
test_pysmall_float_mod(void)
{
    assert_codegen_out("pysmall_float_mod",
                       "1.5\n0.5\n-0.5\n-1.5\n2\n1.5\n0\n");
}

void
test_pysmall_float_mod_zero_faults(void)
{
    assert_fault_position_msg("pysmall_float_mod_zero", "pos_mod_f: float",
                              "modulo by zero");
}

/* `%=` on a shared Dict float value, and its zero-divisor fault. */
void
test_pysmall_shared_float_mod(void)
{
    assert_codegen_out("pysmall_shared_float_mod", "1.5 0.5\n");
    assert_fault_position_msg("pysmall_shared_float_mod_zero",
                              "[1] %= pos_shared_mod", "modulo by zero");
}

/* `with a as x, b as y:` is one defer scope closing right to left. */
void
test_pysmall_with_two_items(void)
{
    assert_codegen_out("pysmall_with_two_items", "302\n306\n");
}

/* `x in (a, b)` and `x in range(...)`. */
void
test_pysmall_in_tuple_range(void)
{
    assert_codegen_out("pysmall_in_tuple_range",
                       "True\nFalse\nTrue\nTrue\nTrue\nFalse\nTrue\nFalse\n"
                       "False\nTrue\nFalse\n5\n");
}

/* `for`/`while` ... `else:`. */
void
test_pysmall_loop_else(void)
{
    assert_codegen_out("pysmall_loop_else",
                       "1\n-1\nwhile done\na 0\na 2\nouter done\nend\n");
}

/* Tuples order lexicographically. */
void
test_pysmall_tuple_order(void)
{
    assert_codegen_out("pysmall_tuple_order",
                       "True True False False\nTrue False True\nFalse\nTrue\n"
                       "True False False\nFalse True\n");
}

/* The walrus, hoisted before its statement, in Python's order. */
void
test_pysmall_walrus(void)
{
    assert_codegen_out("pysmall_walrus",
                       "big 7\ntwo\nlen 3\nv 0\nv 4\nq True\nfirst\nsecond\n4\n"
                       "pb\n8 4\nz 0 3\nz 1 3\nz 2 3\n");
}

/* A walrus before a `yield` lowers natively. */
void
test_pysmall_walrus_yield(void)
{
    assert_codegen_out("pysmall_walrus_yield", "0\n2\n4\n6\n12\n");
}

/* A bare `/` in a parameter list. */
void
test_pysmall_positional_only(void)
{
    assert_codegen_out("pysmall_positional_only", "435\n414\n24\n39\n6\n");
}

/* `f(*t)` spreads a tuple's positions. */
void
test_pysmall_call_spread(void)
{
    assert_codegen_out("pysmall_call_spread", "123\nx4\n789\n11\n123\n");
}

/* The self-recursion rewrites keep `/` and `*t` calls as written. */
void
test_pysmall_posonly_rewrites(void)
{
    assert_codegen_out("pysmall_posonly_rewrites", "10\n10\naaa\n6\n");
}

/* `print(sep=, end=)`, to the print stream, a File and a pipe; the default
 * line (first row) is the same bytes as before. */
void
test_pysmall_print_sep_end(void)
{
    assert_codegen_out("pysmall_print_sep_end",
                       "a b c\na-b-c\nabc\n1, 2.5, True, [1, 2], #P!\n"
                       "no newline ... then more\n\n\nz\nx|y\n"
                       "to+file.\n");
    assert_codegen_out("pysmall_print_sep_end_pipe", "800 100\n");
    assert_codegen_out("pysmall_print_sep_end_pipe_big", "520000 20000\n");
    assert_codegen_out("pysmall_print_kw_order", "v\nF\nf\nS\nE\nx\n");
}

/* divmod: Python's floor signs, floats too, each operand evaluated once. */
void
test_pysmall_divmod(void)
{
    assert_codegen_out("pysmall_divmod",
                       "[3, 1]\n[-4, 1]\n[-4, -1]\n[3, -1]\na\nb\n[3, 2]\nc\n"
                       "-4 3\n[-4, 0.5]\n[-4, -0.5]\nx\ny\n[2, 1]\n3 2\np\nq\n"
                       "[2, 1]\nr\ns\n[3, 3]\n");
}

/* round(x, nd): correct decimal rounding, half to even, both signs of nd. */
void
test_pysmall_round_nd(void)
{
    assert_codegen_out("pysmall_round_nd",
                       "2.67\n2\n4\n0.28\n1\n-0\n1234.57\n1200\n1200\n1400\n"
                       "5.01\n1e+22\n0.3\n123.456\n2\n-2\n");
}

/* round(x, nd) evaluates x then nd, and rounds big values on exact digits. */
void
test_pysmall_round_nd_order(void)
{
    assert_codegen_out("pysmall_round_nd_order",
                       "x\nnd\n2.67\nbig\n8.496350795940573e+17\nbig2\n"
                       "8.59473e+20\nhuge\n2e+23\n");
}

/* int(s, base) in every base rule, both backends. */
void
test_pysmall_int_base(void)
{
    assert_codegen_out(
        "pysmall_int_base",
        "ff 16 255\nFF 16 255\n0xff 16 255\n0xff 0 255\n0o17 0 15\n0b101 0 "
        "5\nbad 017 0\n0 0 0\n00 0 0\n42 0 42\n-101 2 -5\n  +7z   36 287\nzz "
        "36 1295\nbad 12 2\nbad 0x 16\nbad  10\nbad 1_000 10\nbad 12 1\nbad 12 "
        "37\n9223372036854775807 10 9223372036854775807\nbad "
        "9223372036854775808 10\n-9223372036854775808 10 "
        "-9223372036854775808\n7fffffffffffffff 16 9223372036854775807\nbad "
        "8000000000000000 16\nbad 0xff 10\n0b11 16 2833\n"
        "0000000000000000000000000000000000000000000000000000000000000000000000"
        "7 10 7\n");
    assert_codegen_out("pysmall_int_base_order", "s\nb\n31\n");
}

/* hex / oct / bin and the `#` format flag, both backends. */
void
test_pysmall_radix_text(void)
{
    assert_codegen_out(
        "pysmall_radix_text",
        "0xff -0x1 0x0 0o17 -0o10 0b101 0b0 -0b101\n-0x8000000000000000\na\nb\n"
        "0b1100o11\n0x100 0xff\n0xff 0XFF 0o377 0b11111111 -0xff 0x000000ff "
        "-0b11111111 0xff    |\n######ff -0b01   0b101  |\n0xff 0b11\n6162\n");
}

/* `Param.positional_only`: a macro reads the `/`, and the printer writes it. */
void
test_pysmall_param_positional_only(void)
{
    assert_codegen_loaded_out("macro_posonly_reflect", "6\n");
    assert_codegen_loaded_out("params_to_source_posonly",
                              "a: int, b: int, /, c: int, *, d: int\nx: int\n");
}

/* `TaskDecl.type_params`: a macro mints a generic sibling, and the printer
 * writes its type parameters; a minted generic or `@macro` sibling is owned
 * once. */
void
test_pysmall_taskdecl_type_params(void)
{
    assert_codegen_loaded_out("macro_generic_sibling",
                              "3 x 0\ntask g[A, B]():\n    pass\n\n");
    assert_codegen_loaded_out("macro_macro_sibling", "7\n");
}

/* input(): lines, a blank line, the end of the stream, a last line with no
 * newline; and the call in a propagating, helper and condition context. */
void
test_pysmall_input(void)
{
    assert_codegen_out("input_lines",
                       "> [a]\n> []\n> [b]\n> [last]\n> eof 4 EOF when reading "
                       "a line 1800\n4\n");
    (void)remove("pysmall3_input_feed.txt");
    assert_codegen_out("input_contexts", "e1\np:-1\ne3\nq:r:-1 -1\ndone\n");
}

/* `assert cond[, msg]`: the fault's position and message, both backends. */
void
test_pysmall_assert(void)
{
    assert_fault_position_msg_after(
        "assert_in_a_task", "assert n > 0", "6\n",
        "AssertionError: n must be positive, got -4\n  left:  -4\n"
        "  right: 0");
    assert_fault_position_msg_after("assert_plain_and_method",
                                    "assert self.level - i > 0", "1\n",
                                    "AssertionError\n  left:  0\n"
                                    "  right: 0");
    assert_codegen_out("assert_is_a_soft_keyword", "5 [5, 2]\n");
    assert_fault_position_msg_after("assert_user_fault_task", "assert n > 0, n",
                                    "user fault direct\n0\n",
                                    "AssertionError: 0\n  left:  0\n"
                                    "  right: 0");
}

/* exit(): cleanup runs on every task, and no output follows it. The status
 * is pinned by the system rows (the harness compares output only). */
void
test_pysmall_exit(void)
{
    assert_codegen_out("exit_runs_cleanup",
                       "worker defer 2\nslow cleaned up\nmain defer\n");
    assert_codegen_out("exit_in_a_method_and_default", "3\ni 0\ni 1\ni 2\n");
    assert_codegen_out("generic_variadic_binds_t", "1 x 2\n");
    assert_codegen_out("generic_variadic_empty_literal", "1 2\n");
}

/* Unary `+`: identity on int and float, a bool becomes its int value. */
void
test_pysmall_unary_plus(void)
{
    assert_codegen_out("pysmall_unary_plus",
                       "5\n2.5\n1\n-5\n-5\n10\n5\n1.5\n3\n");
}

/* `x is None` / `x is not None` are `== None` / `!= None`. */
void
test_pysmall_is_none(void)
{
    assert_codegen_out("pysmall_is_none",
                       "False\nTrue\nTrue\nFalse\nboth\n22\n3\n");
}

/* `print(sep=, end=)` in a loop, an `if`, a match arm and a method; a
 * File; a faulting sep writes nothing. */
void
test_pysmall_print_sep_end_ctx(void)
{
    assert_codegen_out("pysmall_print_sep_end_ctx",
                       "1 2 3\n1, 2, 3\n1 2 3!\nab\nxy\nonly\n"
                       "1.5<s>True<s>[1, 2]<e>\n0 1 2 \nin_if\narm+1\n"
                       "tag=7;\n");
    assert_codegen_out("pysmall_print_sep_end_file", "a:b|1 2\n");
    (void)remove("pysmall_print_sep_end_file.txt");
}

void
test_pysmall_print_sep_fault(void)
{
    assert_fault_position_msg("pysmall_print_sep_fault", "return xs[i]",
                              "index out of range");
}

/* `&` `|` `^` of two bools is a bool (and `&= |= ^=` keep a bool place
 * bool: a local, a list element, a dict value, a field); with an int, the
 * int; `~True` stays -2. */
void
test_boolops_bitops(void)
{
    assert_codegen_out("boolops_bitops",
                       "False True False True False True\nFalse True True\n"
                       "1 3 0 -2 -2\nFalse\nTrue\n[False, True]\n"
                       "{\"a\": False}\nFalse\nFalse True\n");
}

/* Every comparison chains as in Python: `a OP b OP c` is `a OP b and b OP
 * c`, each operand once, left to right, the first false link ending it. */
void
test_pysmall_chain_mixed(void)
{
    assert_codegen_out("pysmall_chain_mixed",
                       "True False True True\nFalse True True\nTrue False\n"
                       "True False True False\nTrue False False\n");
}

void
test_pysmall_chain_order(void)
{
    assert_codegen_out("pysmall_chain_order",
                       "a b c True\na b False\na b c d False\n"
                       "w x w x w x w 3\nl m l True False\n");
}

void
test_pysmall_chain_kinds(void)
{
    assert_codegen_out("pysmall_chain_kinds",
                       "True True True\nTrue False\nTrue False\nTrue True\n"
                       "True False\n");
}

/* `x in range(lo, hi)` as a chain's last comparison (gitea #1288): the
 * expected lines are CPython's (the case's comments), single evaluation and
 * short-circuit included. */
void
test_pysmall_chain_in_range(void)
{
    assert_codegen_out(
        "pysmall_chain_in_range",
        "True True False\nFalse True\na\nx\nlo\nhi\nTrue\n"
        "a\nx\nFalse\na\nx\nlo\nhi\nFalse\nTrue False False\n"
        "False True\nx\nlo\nhi\nTrue\nx\nlo\nhi\nFalse\nx\nhi\nTrue\n10\n");
}

/* An `await` whose result the expression lowering cannot hold (by-ref, enum,
 * `T ! E`, `T | None`) at a match head, as a call argument and in a `return`
 * value lowers through the A-normal-form hoist (codegen_park_hoist.c). */
void
test_lower_await_units(void)
{
    assert_codegen_out("lower_await_match_and_args",
                       "ok 6\nbad -4\nsome 6\nnone\ngreen\nnote left\n"
                       "7 9 tail\n16\n");
    assert_codegen_out("lower_await_return", "4 5\n11\nok 7\nbad -3\n");
    assert_codegen_out("lower_await_order", "note L\nmk 3\nnote R\n15\n");
}

/* A left sibling spilled ahead of a hoisted await faults before the await
 * parks (the child, which prints late, is cancelled), at the statement's
 * line. */
void
test_lower_await_left_sibling_faults(void)
{
    assert_fault_position_msg("lower_await_left_sibling_faults",
                              "print(la3_pair(xs[5], await h))",
                              "index out of range");
}

/* Keyword-only parameters lower natively: the checker binds every keyword
 * argument to its position. */
void
test_lower_kwonly_params(void)
{
    assert_codegen_out("lower_kwonly_params", "4321\n251\n4122\n6543\n");
}

/* The hoist never moves a `! TaskFault` view (here a ternary arm beside a
 * park): the view's own fence keeps declining the shape by name. */
void
test_lower_await_fault_view_declines(void)
{
    assert_codegen_gate_declines("lower_await_fault_view_in_ternary", 1);
}

/* A comprehension that is not the whole value of a binding, a `return` or a
 * `for` is built into a temp first (codegen_park_hoist.c), in sync and
 * parking tasks alike. */
void
test_lower_comp_args(void)
{
    assert_codegen_out("lower_comp_args",
                       "g 1\nh 1\nh 2\nh 3\ng 2\n63\n1,2,3\n2 -6\n"
                       "{\"a\": 1, \"bb\": 2}\n"
                       "[0, 2, 3] [[1, 2, 3], [2, 4, 6], [3, 6, 9]]\n"
                       "n 2\nsix\nFalse\n-1\n18\n4.5\n");
    assert_codegen_out("lower_comp_beside_park",
                       "slow 1\nnote 1\nnote 2\nslow 2\n1 [2, 3] 2\n");
    assert_codegen_out("lower_comp_heads",
                       "[0, 2, 4]\n{\"a\": [2, 4]} [6, 7]\n");
}

/* The left sibling runs, then the hoisted comprehension faults at the
 * statement's line. */
void
test_lower_comp_fault(void)
{
    assert_fault_position_msg_after(
        "lower_comp_fault", "print(lcf_g(1), [10 // y for y in ys], lcf_g(2))",
        "g 1\n", "division by zero");
}

/* A local that is None at a point holds the one value None: its store goes
 * (a call in it still runs) and its reads are the literal (the park hoist's
 * unit-local erasure); a None-returning call read as a value runs first. */
void
test_lower_none_locals(void)
{
    assert_codegen_out("lower_none_locals",
                       "None\nNone\n6\nnothing 1\nNone\nnothing 2\n"
                       "None\nnothing 5\nnothing 6\n");
    assert_codegen_out("lower_none_error_union",
                       "None\nh ran\nok None\nerr -2\n");
}

/* A match over `T ! E` mixing error and ok-value arms: the park hoist splits
 * it by family (an error value never matches an ok pattern), each family in
 * its own order (gitea #1299). */
void
test_lower_match_split(void)
{
    assert_codegen_out("lower_match_split",
                       "big 500\ncap sq 500\npother\nvery bad -7\nbad -7\n"
                       "pbad -7\nworse deep\nworse deep\npbad -20\nbad -2\n"
                       "bad -2\npbad -2\nsq 3\ncap sq 3\npthree\nother\n"
                       "ci 1\npzero\nzero\nbad -1\nfour\nk 10\n53\n");
}

/* An ok arm before the error arms takes the ok half only, on both backends
 * (gitea #1395). */
void
test_lower_match_value_first(void)
{
    assert_codegen_out(
        "lower_match_value_first",
        "ok 3 first 3 any ok ok\nzero first 0 any ok zero\n"
        "bad -2 bad -2 bad -2 bad -2\nworse deep\nbad -1\none\ntwo\nnine\n"
        "rest\nfour ok 1 bad -2\nok2 ok3 three\nzero ok1 tok1\n"
        "z zero tok0\n");
}

/* A tuple or list pattern on the ok half of a `T ! E` match reads the ok half
 * only, on both backends (gitea #1458). */
void
test_lower_match_seq_ok_half(void)
{
    assert_codegen_out("lower_match_seq_ok_half",
                       "pair 3 4 pair 3 4 other\npair 0 1 pair 0 1 zero 1\n"
                       "pair 7 8 pair 7 8 big 7\nbad -2 bad -2 bad -2\n"
                       "worse deep\nbad -1\nlist 4 8\nm 3 4 m bad -4\n");
}

/* A generator's yield-bearing `for` over a field, a call or a method call is
 * evaluated once into the step frame; `for s in s:` declines (gitea #1278,
 * #1382). */
void
test_lower_gen_for_iterable(void)
{
    assert_codegen_out("lower_gen_for_iterable",
                       "10\n20\nnums 5\n5\n6\n1\n1\nA\nB\n1\n2\n2\n4\n"
                       "inner 0\ngot 0\ninner 1\ngot 2\ninner 2\ngot 4\n");
    assert_fault_position_msg_after("lower_gen_for_iterable_fault",
                                    "for v in rows[k]:", "1\n",
                                    "index out of range");
    assert_codegen_gate_declines("lower_gen_for_self_target_declines", 3);
}

/* A comprehension's element is checked against the slot's element type
 * (gitea #1327). */
void
test_lower_comp_expected_elem(void)
{
    assert_codegen_out(
        "lower_comp_expected_elem",
        "[[1, None], [2, None]]\n[None, 2]\n[1, 2]\n5\n[[], []]\n");
    assert_codegen_out("lower_comp_expected_none", "[None, None]\n");
}

/* The expected element type reaches a multi-`for` comprehension (gitea #1401),
 * which the C backend runs as nested loops into its destination, in every
 * block context (gitea #1485). */
void
test_lower_comp_multi_for_expected_elem(void)
{
    assert_codegen_out("lower_comp_multi_for_expected",
                       "[1, 1, 2, 2] [3] [1, 1, 1, 1, 2, 2, 2, 2] "
                       "[[1, None], [1, None], [2, None], [2, None]]\n"
                       "4184\n");
    assert_codegen_out("lower_comp_multi_for_contexts",
                       "[1, 2, 3]\n[0, 0, 0]\n[1, 1, 2]\n"
                       "12 [0, 1, 2, 2, 3, 4]\n[2]\n[1, 2, 3]\n"
                       "[2, 4, 4, 6, 6, 6]\n[9, 9, 10, 10, 11, 11]\n"
                       "[1, 2, 2, 3, 3, 3]\n[1, 1, 2, 2, 3, 3]\n"
                       "[0, 2, 4, 6]\n3\n3\n"
                       "[\"12\", \"13\", \"21\", \"23\", \"31\", \"32\"]\n"
                       "[0.5, 0.5, 1, 1, 1.5, 1.5]\n2\n3\n3\n"
                       "[1, 2, 2, 3, 3, 3]\n18\n"
                       "[[], [1, 2, 3], [1, 1, 2, 2, 3, 3]]\n");
    assert_codegen_out("lower_comp_multi_for_parks",
                       "[3, 4] 3\n[2, 2, 2, 3, 3, 3]\n[6, 6, 7, 7]\n"
                       "[\"aba1\", \"cc2\", \"cc2\"]\n");
}

/* A comprehension bound to a name it reads reads the old value: the C
 * backend builds it into a temp first (gitea #1485). */
void
test_lower_comp_reads_target(void)
{
    assert_codegen_out("lower_comp_reads_target",
                       "[2, 3]\n[11, 21, 12, 22]\n[2, 3]\n[10, 10, 20, 20]\n");
    /* A fault midway stores nothing: the defer reads the old list. */
    assert_fault_position_after("lower_comp_fault_keeps_target",
                                "ys = [10 // (n - x) for x in [0, 1, 2]]",
                                "[1, 2]\n");
    assert_fault_position_after(
        "lower_comp_multi_for_fault_keeps_target",
        "ys = [10 // (n - x) for x in [0, 1, 2] for y in [1]]", "[1, 2]\n");
    assert_fault_position_after(
        "lower_comp_reads_target_fault",
        "ys = [10 // (n - x) for x in [0, 1, 2] for y in ys]", "[1, 2]\n");
}

/* A generic's `Chan[T]` is checked at each instantiation (gitea #1333). */
void
test_lower_generic_chan(void)
{
    assert_codegen_out("lower_generic_chan", "1\nx\n3 y 4\n");
    assert_codegen_out("lower_generic_request_chan", "ok\n7\n");
}

/* A comprehension's tuple targets are positions of one element (gitea
 * #1268). */
void
test_lower_comp_tuple_targets(void)
{
    assert_codegen_out("lower_comp_tuple_targets",
                       "[\"a=1\", \"bb=2\"]\n{\"bb\": 20}\n[\"x\", \"yy\"]\n"
                       "{2, 3}\n[3, 7]\n[2, 4] 100\n[6]\n[2, 4]\n"
                       "[[\"a0\"], [\"bb0\", \"bb1\"]]\n"
                       "[\"a1\", \"bb2\"] {2: \"bb\"}\n"
                       "[\"x\", \"y\"] 3\n2\n11 12\n");
}

/* Keyword construction of a struct (gitea #1302): keywords in any order,
 * defaults filled, effects in written order; both backends see the
 * positional constructor the checker rewrites it into. */
void
test_pykwctor(void)
{
    assert_codegen_out("pykwctor",
                       "1 2 []\n3 5 []\n1 5 [9]\nf 1\nf 2\n1 2\nf 3\n"
                       "3 5 [1, 2]\n4 x\n2 3\n1 3\n3 2\n");
}

/* Empty container defaults on struct fields: `{}`, `set()` and `[]` take
 * their element types from the field, in a method and after a park, each
 * instance its own container (gitea #1538). */
void
test_pykwctor_empty_container_defaults(void)
{
    assert_codegen_out("pykwctor_empty_container_defaults",
                       "3 0 3 0 True\n1\n");
}

/* A `{}` default in a Set field builds a Set, each instance its own (gitea
 * #1538). */
void
test_pykwctor_set_brace_default(void)
{
    assert_codegen_out("pykwctor_set_brace_default", "1 0 True\n");
}

/* A task named as a function-typed field's default gets its thunk: the
 * default, a keyword override, a method call, after a park (gitea #1544). */
void
test_pykwctor_task_value_default(void)
{
    assert_codegen_out("pykwctor_task_value_default", "2 5 8 2\n");
}

/* A task named only in defaults nothing omits: its thunk record goes
 * unread and the generated C still compiles under -Werror (gitea #1544). */
void
test_pykwctor_task_value_default_unread(void)
{
    assert_codegen_out("pykwctor_task_value_default_unread", "6 10 2\n");
}

/* A skipped middle field whose default is an enum member takes it, resolved in
 * the struct's module, on both backends (gitea #2000). */
void
test_pykwctor_enum_default(void)
{
    assert_codegen_out("pykwctor_enum_default",
                       "2 True 7\n3 True 1\n4 5 99\nx 5 8\n");
}

/* An enum's default text and iteration (gitea #1277): `Color.GREEN` in
 * str(), an f-string hole, print and every printed container; `for m in E`
 * yields members; every block context. */
void
test_pyenum_text(void)
{
    assert_codegen_out("pyenum_text",
                       "Color.RED Color.RED <Color.RED> 9 1\nTrue\n"
                       "Perm.RW Perm.W|X Perm.R|W|X\nBits(0) Perm.NONE\n"
                       "Pix(Color.BLUE, 3)\nBox(Color.RED)\n"
                       "{Color.RED: Perm.X}\n[Color.GREEN, 2]\n"
                       "{Color.BLUE} [Color.RED, Color.GREEN]\nColor.RED\n"
                       "SOUTH on! [on!]\n");
    assert_codegen_out("pyenum_iter", "Color.RED\nColor.GREEN\nColor.BLUE\n"
                                      "[Color.RED, Color.GREEN, Color.BLUE]\n"
                                      "[\"Perm.R\", \"Perm.W\"]\n");
    assert_codegen_out("pyenum_text_contexts",
                       "[Color.GREEN]\nif Color.RED\nelse Color.GREEN\n"
                       "arm Color.GREEN\nColor.RED\nin domain Color.GREEN\n"
                       "gColor.RED0\ngColor.RED1\n");
}

/* An enum value's `.name` and `.value` (gitea #1277): the identifier, the
 * int or a str enum's declared text; a member or method of that name wins;
 * every block context. */
void
test_pyenum_name_value(void)
{
    assert_codegen_out("pyenum_name_value",
                       "RED 1 3 2\nR|W True 4\nHIGH high! low!\nmine value 7\n"
                       "GREEN 2 GREEN\n[\"RED\", \"GREEN\"] RED=1\n");
    assert_codegen_out("pyenum_name_value_contexts",
                       "GREEN:2\nif RED\nelse GREEN\narm GREEN\nRED\n"
                       "in domain 2\n2\n3\n");
}

/* A plain enum orders by value (gitea #1277): the operators, sorted, sort,
 * min and max. */
void
test_pyenum_order(void)
{
    assert_codegen_out(
        "pyenum_order",
        "Color.RED Color.GREEN\nFalse True True False\nTrue False\n"
        "[Color.GREEN, Color.BLUE, Color.RED] [Color.RED, Color.BLUE, "
        "Color.GREEN]\n[Color.RED, Color.BLUE, Color.GREEN]\n"
        "[Color.GREEN, Color.BLUE, Color.RED]\n"
        "Color.GREEN Color.RED Color.BLUE Color.RED\n"
        "True [Color.RED, Color.BLUE, Color.GREEN]\nin domain True\nlt\n");
}

/* A format spec on an enum applies to its text (gitea #1431): CPython 3.14
 * gives ' Color.GREEN' for f"{Color.GREEN:>12}". */
void
test_pyenum_format(void)
{
    assert_codegen_out("pyenum_format",
                       "[ Color.GREEN] [Color.GREEN ] [ Color.GREEN ] "
                       "[**Color.GREEN**] [Color]\n"
                       "[  Perm.W] [Perm.R|X----] [  Perm.R|X  ]\n"
                       "[  SOUTH] [###on!] [on!  ]\n"
                       "_Color.GREEN (  Color.RED  )\n"
                       "[  small] [Color.GREEN  ]\n"
                       "[ Color.RED]\n[Color.GREEN=]\n");
}

/* `Color.GREEN <= Color.GREEN` is one C enum constant on both sides, which
 * clang (not gcc) rejects under -Werror as a self-comparison: the emitter
 * hides one side. Text pin, so a gcc-only box sees the clang failure. */
void
test_pyenum_order_selfcmp_hidden(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", "pyenum_order", &loaded, &diag),
        diag.msg);
    static char c[262144];
    emit_c_text(loaded.merged, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_cgbitcmp_opaque(velo_user_Color___S___GREEN) <= "
                  "velo_user_Color___S___GREEN"),
        "the enum-member self-comparison is not hidden");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(c, "(velo_user_Color___S___GREEN <= "
                  "velo_user_Color___S___GREEN)"),
        "a bare enum-member self-comparison reached the C");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "(velo_user_Color___S___SCARLET <= "
                  "velo_user_Color___S___RED)"),
        "two different members must stay a bare comparison");
    velo_lang_loaded_free(&loaded);
}

/* `@property`: a read-only computed field (gitea #1277). */
void
test_pyproperty(void)
{
    assert_codegen_out("pyproperty", "6 2x3 12 7\n[6, 1] 1\nhi\ndot 12 6\n"
                                     "in domain 6\nw6\n6\n1\n");
}

/* `@staticmethod`: a method with no self, called on the type (gitea #1277).
 */
void
test_pystaticmethod(void)
{
    assert_codegen_out("pystaticmethod", "3 6 0 8\n0\n1\narm 10\n"
                                         "in domain 14\nw8\n0\n2\n");
}

/* Destructuring and chained stores (gitea #1269): the right side once,
 * then the targets left to right; element and field targets; a chain's
 * targets alias one value; nested target lists, in a `for` too; a starred
 * target; every block context; a faulting right side stores nothing; a
 * struct's invariant re-tested after the last store. */
void
test_pyunpack(void)
{
    assert_codegen_out("pyunpack_chain_bare",
                       "make ab\n7 7\nhihihi\n1 two\n3 x [3, \"x\"]\n2 1\n"
                       "[5, 6.5]\n[4, 2, 3, 1]\nmake xs\n[4, 7, 7, 1]\n2 1\n"
                       "9 9\n[[1, 2, 3], [0]] [1, 2, 3]\n10 20\n"
                       "[1, 2] [3, \"a\"]\n");
    assert_codegen_out("pyunpack_chain_alias",
                       "[1, 2, 3] [1, 2, 3]\n2 2 30\n2\n"
                       "[[1, 2, 3], [1, 3]] 3 2\n");
    assert_codegen_out("pyunpack_order",
                       "[5, 0, 0] 1\n[5, 0, 9] 2\n{\"a\": 3, \"b\": 1}\n"
                       "[0, 0, 2] 2\n[0, 0, 1] 1\n");
    assert_codegen_out("pyunpack_contexts",
                       "3 1\n1 10\n2 2\n0 1\n1 2\n3 2\n5 4\n1 2 3 3\n4 5\n"
                       "x y\nbody\nd1 d2\n[1, 1, 2, 3, 5]\n");
    assert_codegen_out(
        "pyunpack_nested",
        "1 two 3\n1 2 3 x\n1 2 b 3.5\n1 p\n3 q\n5 r\nab 1\n1\n2\n3 4\n"
        "6\n7 8 9\nx 1 y\n"
        "[5, 0] [\"\", \"6\"] 7\n[\"m1a\", \"n2b\"]\n"
        "[\"7:g:0.5\"]\n4 w 5\n0 d 9\n");
    assert_fault_position_msg_after("pyunpack_fault_rhs", "a, b = 3, xs[5]",
                                    "after 0 0\n", "index out of range");
    assert_codegen_out("pyunpack_star",
                       "1 [2, 3, 4]\n1 [2, 3] 4\n[\"a\", \"b\"] c\n1 [] 2\n"
                       "7 [8, 9] [0, 10]\n3 [4] [3, 4]\n[1, 2] 3\n0 [5]\n5\n"
                       "4 [5]\n1 [2, 3]\n[4] 5\nx [\"y\"]\nbody\n"
                       "d1 [\"d2\"]\n[8, 7]\n");
    /* The expected lines are CPython's (the case's comments): parity
     * alone cannot see this class, both backends agreed on the wrong
     * answer. */
    assert_codegen_out(
        "pyunpack_alias",
        "[1, 1, 3] 2 3\n[1, 1, 3] [2, 3]\n[3, 2, 3] [1, 2]\n"
        "[[1, 1], [3, 4]] 2 [3, 4]\n[9, 2] 9 9\n[1, 1] 2 [1, 1]\n"
        "[1, 2, 1] [2] 3\n100 101\n"
        "[[1]] [2, 3]\n");
    assert_codegen_out("pyunpack_nested_fresh",
                       "[1] [2, 3] [5] [6]\n[1] [1, 4] [1] [1]\n"
                       "[7] [8, 5] [9] [10] [11] [12] [13] [14]\n"
                       "[1, 3] [2, 3] [7] [8]\n");
    assert_codegen_out("pyunpack_fresh_marks",
                       "[[2]] [3, 4]\n[[7], [5]] [2]\n[1, 6] [7]\n"
                       "[1] [4, 7] [5] [6]\n");
    assert_fault_position_msg_after(
        "pyunpack_star_short", "a, *b, c = xs", "after 0 0\n",
        "not enough values to unpack (expected at least 2)");
    /* An invariant re-tested once, after the last store: every row would
     * fault half-way if it were re-tested after each. */
    assert_codegen_out("pyunpack_invariant", "3 4\n10 20\n7 7\n0 1 0 9\n"
                                             "30 40\n-1 0 4\n2 [5, 6]\n"
                                             "1 2\n50 51\n2 [0, 3]\n");
    assert_fault_position_msg_after("pyunpack_invariant_fault",
                                    ".lo, r.hi = 50, 45", "after 50 45\n",
                                    "'Range' broke its invariant");
    /* A List longer than the targets: CPython's message. */
    assert_fault_position_msg_after("pyunpack_surplus", "h, k = ys",
                                    "1 2\n1 [2, 3]\n[1, 2] 1 2\nafter 0 0\n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_range_surplus", "h, k = range(5)",
                                    "0 1\nafter 0 0\n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_bytes_surplus", "h, k = b\"abc\"",
                                    "97 98\nafter 0 0\n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_str_surplus", "h, k = \"abc\"",
                                    "x y\nafter  \n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_array_surplus", "h, k = q",
                                    "after 0 0\n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_tensor_surplus", "h, k = w",
                                    "after 0 0\n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_surplus_nested",
                                    "(b, c) = 1, [2, 3, 4]", "after 1\n",
                                    "too many values to unpack (expected 2)");
    /* A struct through __len__ and __getitem__ (gitea #1432). */
    assert_codegen_out("pyunpack_struct",
                       "len\n1 2\nlen\n3 4 5\nlen\n6 7 6\nlen\n[8, 9]\n"
                       "x y x 1 y 2\n");
    assert_fault_position_msg_after("pyunpack_struct_surplus", "a, b = Trio()",
                                    "after 0 0\n",
                                    "too many values to unpack (expected 2)");
    assert_fault_position_msg_after("pyunpack_struct_short", "a, b = One()",
                                    "after 0 0\n",
                                    "not enough values to unpack (expected 2)");
}

/* A generator expression as an eager consumer's sole argument (gitea
 * #1268). */
void
test_lower_genexp_args(void)
{
    assert_codegen_out("lower_genexp_args",
                       "3 1.5\nsq 3\nsq 1\nsq 2\n14\n1 6\n2\n3, 1, 2\nabb\n");
}

/* A multi-`for` comprehension through the prelude's `_flatten` (gitea
 * #1268). */
void
test_lower_multi_for(void)
{
    assert_codegen_out("lower_multi_for",
                       "f 1\ne 1 1\ne 1 11\nf 2\ne 2 2\ne 2 12\nf 3\n"
                       "e 3 3\ne 3 13\n[1, 11, 4, 24, 9, 39]\n[3, 4, 5]\n6\n"
                       "[134, 135, 234, 235]\n[1, 2, 3]\n36\n1, 2, 3\n"
                       "[1, 100, 2, 200, 3, 300]\n[\"\", \"\", \"b\"]\n");
}

/* A comprehension over a generator with a pure element, and the
 * interleaving `for` loop (gitea #1397). */
void
test_lower_comp_over_generator(void)
{
    assert_codegen_out("lower_comp_over_generator",
                       "gen 0\ngen 1\n[0, 2]\nsq 0\nsq 1\n[0, 1]\n"
                       "gen 0\ngen 1\n[3, 3]\ngen 0\ngen 1\n[True, False]\n"
                       "gen 0\ngen 1\n[\"0\", \"\"]\n"
                       "gen 0\nsq 0\ngen 1\nsq 1\n1\n");
}

/* A returned comprehension and a bulk call's comprehension source in a task
 * that parks: the loop var's frame field takes the element's type (gitea
 * #1541). */
void
test_lower_comp_return_in_parking_task(void)
{
    assert_codegen_out("lower_comp_return_in_parking_task",
                       "[\"\", \"c\", \"e\"] [1.75, 2.625] [2, 3] "
                       "[1.5, 2.25]\n");
}

/* A literal or None tested against an optional is a minted capture plus a
 * guard on both backends (gitea #1334). */
void
test_lower_optional_value_patterns(void)
{
    assert_codegen_out(
        "lower_optional_value_patterns",
        "-1\n-1\n-1\n8\nzero-or-none guarded none other\nthree other\n"
        "none-or-a none-or-a b rest\nred-or-none red-or-none green\n"
        "none-3 five-or-none 4 five-or-none 1\nx 6\nboth none one-s\n"
        "one-s s t\nnn or tuple t other n7\nt other\nr none r some\n"
        "bad -1\nok none\nthree-four\nthree-four\nv 8\n");
}

/* Call arguments evaluate as written, keywords included, then the omitted
 * defaults by parameter (95_arg_order.velo), in every call form: a task, a
 * `**kwargs` extra, a body-less `@native`, a spawn and a sync call to an
 * async task, a generator, print's keywords (a self tail call:
 * tail_call_keyword_order). */
void
test_arg_order_task_keywords(void)
{
    assert_codegen_out("arg_order_task_keywords",
                       "b\na\nc\n123\na\nc\nb\n123\nc\nb\na\n123\n");
    assert_codegen_out("arg_order_defaults_last",
                       "a\nd\ndefault b\ndefault c\n1234\n"
                       "d\na\nc\ndefault b\n1254\n");
    assert_codegen_out("arg_order_kwargs_extras", "z\na\ny\n6\na\nr\nz\n6\n");
    assert_codegen_out("arg_order_reads_after_effect", "11\n");
    assert_codegen_out("arg_order_struct_reflected",
                       "a\nb\nFalse\na\nb\nTrue\na\nb\nTrue\na\nb\nTrue\n"
                       "x\no\nTrue\nFalse True True\na\nb\nTrue True\n"
                       "x\ng\nTrue\n");
    assert_codegen_out("arg_order_struct_in_literal", "o\nTrue\nTrue\n");
    assert_fault_position_msg_after(
        "arg_order_struct_reflected_none_receiver", "print(ao13_s(\"a\") > b)",
        "start\na\n", "cannot call method '__lt__' on a None value");
}

void
test_arg_order_other_call_forms(void)
{
    assert_codegen_out("arg_order_native_keywords", "k\nx\n16\nx\nk\n4\n");
    assert_codegen_out("arg_order_spawn_keywords", "b\na\n12\nb\na\n34\n");
    assert_codegen_out("arg_order_generator_keywords", "hi\nlo\n1\n2\n");
    assert_codegen_out("arg_order_print_keywords",
                       "end\nsep\nx-y!\nsep\nend\nz.\n");
}

/* A store evaluates in Python's order (110_assign_order.velo, gitea #1484,
 * execution-order.md G15): a plain `=` its value first, then the target's
 * parts left to right; an augmented one its target first. The fault rows pin
 * which side faults first. */
void
test_assign_order(void)
{
    assert_codegen_out("assign_order_plain",
                       "value\nindex\nvalue\nkey\nvalue\nindex\nvalue\nobj\n"
                       "index\nvalue\nindex\nvalue\nindex\nindex\n"
                       "[0, 9, 0] 2 3 [0, 8] 0 [5]\n");
    assert_codegen_out("assign_order_slice_chain_unpack",
                       "value\nrow\nlo\nhi\nvalue\nindex\nv1\nv2\ni1\ni2\n"
                       "[0, 7, 0] [4, 1, 0] [2, 0, 4]\n");
    assert_codegen_out("assign_order_augmented",
                       "index\nvalue\nindex\nvalue\nkey\nvalue\n[6, 2] 7 3\n");
    assert_codegen_out("assign_order_method",
                       "value\nindex\nvalue\nindex\n[\"a\", \"z\"] [0, 6]\n");
    assert_codegen_out("assign_order_parks",
                       "child\nindex\nvalue\nindex\nvalue\nindex\n[10, 11]\n");
    assert_codegen_out("assign_order_walrus_value",
                       "value\nindex\n[0, 2, 0] 2\n");
    assert_fault_position_msg_after("assign_order_value_faults_first",
                                    "[as7_t(\"index\", 0)] = ys", "value\n",
                                    "index out of range");
    assert_fault_position_msg_after("assign_order_target_faults_after_value",
                                    "[0] = as8_t", "value\nrow\n",
                                    "index out of range");
    assert_fault_position_msg_after(
        "assign_order_augmented_target_faults_first", "[as9_t(\"index\", 7)]",
        "index\n", "index out of range");
    assert_codegen_out("assign_order_call_receiver",
                       "value\nmk\nvalue\nmk\nmk\nvalue\nmk\nmk\n5 s1\n");
    assert_fault_position_msg_after("assign_order_call_receiver_none",
                                    ".n = as11_v(1)", "value\nmaybe\n",
                                    "field assignment on None");
}

/* Where a crossing argument is copied (96_spawn_copy_point.velo, gitea
 * #1369): a spawn's where it is evaluated, keywords in their written place;
 * a sync call to an async task, a generator, a send and an ask after every
 * argument has run. A `*args` / `**kwargs` spawn is the VM's alone. */
void
test_spawn_copy_point(void)
{
    assert_codegen_out("spawn_copy_positional", "1\n1\n1\n3\n");
    assert_codegen_out("spawn_copy_effect_in_copied", "111\n211\n");
    assert_codegen_out("spawn_copy_keywords", "11\n1\n11\n1\n");
    assert_codegen_out("spawn_copy_sync_call", "11\n11\n11\n");
    assert_codegen_out("spawn_copy_sync_call_effects", "221\n221\n113\n");
    assert_codegen_out("spawn_copy_shares_elsewhere", "11\n11\n11\n11\n");
    assert_codegen_gate_declines("spawn_copy_extras", 10100);
}

/* gitea #1800 (DEC-ND-6, 131_protocol_refusal.velo): a File behind a
 * PROTOCOL value at a spawn argument is refused per VALUE at run time, in the
 * VM's words and at the VM's position, while every other value of the same
 * protocol crosses (the program lowers natively, where it declined whole). */
void
test_protocol_refusal_spawn_arg(void)
{
    assert_fault_position_msg(
        "prefuse_spawn_arg_file", "g = spawn use(h) inside d",
        "cannot cross the spawn argument: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg(
        "prefuse_spawn_arg_early", "g = spawn use(h, noisy()) inside d",
        "cannot cross the spawn argument: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg(
        "prefuse_spawn_arg_cut", "g = spawn use(h) inside d",
        "cannot cross the spawn argument: protocol Has holds a File at "
        "Holder.<..> (open set)");
    assert_fault_position_msg(
        "prefuse_spawn_arg_nested", "g = spawn use(h) inside d",
        "cannot cross the spawn argument: protocol Has holds a File at "
        "Holder.i.f (open set)");
    assert_fault_position_msg(
        "prefuse_spawn_arg_struct_field", "g = spawn use(b) inside d",
        "cannot cross the spawn argument: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_spawn_arg_held_refused", "g = spawn use(p) inside d", "",
        "cannot cross the spawn argument: protocol Has holds a File at "
        "Holder.i.f (open set)");
    /* absolute: both backends agree on the answer, and it is the right one */
    assert_codegen_out("prefuse_spawn_arg_other_satisfier", "1\n41\n");
    assert_codegen_out("prefuse_spawn_arg_none_crosses", "7\n");
    /* the refusal walk does not follow a cycle, and not a tuple position */
    assert_codegen_gate_declines("prefuse_spawn_arg_cyclic", 3);
    assert_codegen_gate_declines("prefuse_spawn_arg_tuple_declines", 10);
    assert_codegen_gate_declines("prefuse_spawn_arg_sum_variant_declines", 1);
}

/* gitea #1800 (DEC-ND-6, 131_protocol_refusal.velo): the channel element
 * edge, a send and an ask's request. A File behind a protocol value is
 * refused per value at the send, and so is a Chan or shared collection (a
 * spawn argument shares those); the fault line and position are the VM's. */
void
test_protocol_refusal_chan_elem(void)
{
    assert_fault_position_msg(
        "prefuse_chan_elem_file", "send(ch, h)",
        "cannot cross the channel element: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_chan", "send(ch, Resp(200, ChanSrc(inner)))",
        "cannot cross the channel element: protocol Src holds a Chan at "
        "ChanSrc.c (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_nested", "send(ch, Holder(Inner(stdin())))",
        "cannot cross the channel element: protocol Has holds a File at "
        "Holder.i.f (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_chan_nested", "send(ch, Holder(Inner(Chan(1))))",
        "cannot cross the channel element: protocol Has holds a Chan at "
        "Holder.i.c (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_early", "send(ch, Holder(stdin()))",
        "cannot cross the channel element: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_struct_value", "send(ch, Box(5, Holder(stdin())))",
        "cannot cross the channel element: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_ask_request", "t = ask(inbox, Holder(stdin()))",
        "cannot cross the channel element: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_nested_window",
        "send(ch, Resp(mk(o), ChanSrc(inner)))",
        "cannot cross the channel element: protocol Src holds a Chan at "
        "ChanSrc.c (open set)");
    /* a generic satisfier by its source spelling, never its C symbol */
    assert_fault_position_msg(
        "prefuse_chan_elem_generic_name", "send(ch, G(inner))",
        "cannot cross the channel element: protocol Has holds a Chan at "
        "G[int].c (open set)");
    assert_fault_position_msg(
        "prefuse_chan_elem_generic_long_name", "send(ch, Pair(inner, \"x\"))",
        "cannot cross the channel element: protocol Has holds a Chan at "
        "Pair.c (open set)");
    /* absolute: the other satisfier crosses, a bare Chan field is shared, a
     * spawn argument shares a Chan behind a protocol */
    assert_codegen_out("prefuse_chan_elem_other_satisfier", "3\n41\n");
    assert_codegen_out("prefuse_chan_elem_struct_chan_shares", "14\n");
    assert_codegen_out("prefuse_spawn_arg_chan_shares", "6\n");
    assert_codegen_out("prefuse_chan_elem_deepcopy_in_value", "5\n");
    /* the edges and shapes still declined */
    assert_codegen_gate_declines("prefuse_chan_elem_list_declines", 1);
}

/* gitea #1800 (DEC-ND-6, 131_protocol_refusal.velo): the channel reply edge.
 * A reply refused behind a protocol carries its note to the asker, which
 * faults at its ask, as the VM's adopt does; the replier goes on. */
void
test_protocol_refusal_chan_reply(void)
{
    assert_fault_position_msg_after(
        "prefuse_chan_reply_file", "h: Has = ask(inbox, 4)", "served 4\n",
        "cannot cross the channel reply: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_chan_reply_chan", "h: Has = ask(inbox, 4)", "served 4\n",
        "cannot cross the channel reply: protocol Has holds a Chan at "
        "ChanSrc.c (open set)");
    assert_fault_position_msg_after(
        "prefuse_chan_reply_nested", "o: Outer = ask(inbox, 4)", "served 4\n",
        "cannot cross the channel reply: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_chan_reply_discarded", "ask(inbox, j)",
        "ask 0\nask 1\nask 2\n",
        "cannot cross the channel reply: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_chan_reply_defer_reads_binding", "h = ask(inbox, j)",
        "got 0\ngot 10\nlast 10\n",
        "cannot cross the channel reply: protocol Has holds a File at "
        "Holder.f (open set)");
    /* absolute: the other satisfier crosses */
    assert_codegen_out("prefuse_chan_reply_other_satisfier", "10\n");
}

/* gitea #1800 (DEC-ND-6, 131_protocol_refusal.velo): the await result and
 * select capture edges. A child's protocol result its copy refuses is
 * fulfilled with the note; the await or select that reads it faults at its own
 * statement, as the VM's adopt does. */
void
test_protocol_refusal_await(void)
{
    assert_fault_position_msg_after(
        "prefuse_await_file", "y: Has = await b", "made 1\nmade 2\ngot 1\n",
        "cannot cross the await result: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_await_loop", "x: Has = await h", "loop 0 0\nloop 1 1\n",
        "cannot cross the await result: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg("prefuse_await_hoisted", "print(use(await b))",
                              "cannot cross the await result: protocol Has "
                              "holds a File at Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_select_capture", "select:", "before\n",
        "cannot cross the select capture: protocol Has holds a File at "
        "Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_select_loser", "x: Has = await h", "first 5\n",
        "cannot cross the await result: protocol Has holds a File at "
        "Holder.f (open set)");
    /* absolute: a refused result nobody awaits is no fault */
    assert_codegen_out("prefuse_await_unawaited",
                       "made 1\nmade 2\ngot 1\nunawaited fine\n");
    /* the shapes still declined */
    assert_codegen_gate_declines("prefuse_await_sync_called_declines", 3);
    assert_codegen_gate_declines("prefuse_await_fault_view_declines", 4);
}

/* gitea #1800 (DEC-ND-6, 131_protocol_refusal.velo): `x.deepcopy()`. A File
 * behind a protocol value is refused per value by the copy and faults its
 * statement with the VM's text and position; a Chan there is shared. */
static void
test_protocol_refusal_deepcopy(void)
{
    assert_fault_position_msg_after(
        "prefuse_deepcopy_file", "g: Has = h.deepcopy()", "3\nbefore\n",
        "cannot deep-copy: protocol Has holds a File at Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_deepcopy_struct_value", "c2 = b2.deepcopy()",
        "4 1\nbefore\n1 4\n",
        "cannot deep-copy: protocol Has holds a File at Holder.f (open set)");
    assert_fault_position_msg_after(
        "prefuse_deepcopy_return", "return h.deepcopy()", "dup\n",
        "cannot deep-copy: protocol Has holds a File at Holder.f (open set)");
    /* absolute: a Chan behind the protocol is shared */
    assert_codegen_out("prefuse_deepcopy_chan_shares", "7\n");
}

/* gitea #310: a parking call nested in an expression lowers through the
 * A-normal-form hoist. The stdout is absolute, since a hoist that reordered
 * both backends' shared answer is what a parity diff alone cannot see. */
static void
test_codegen_park_hoist(void)
{
    assert_codegen_out(
        "park_hoist_print_and_args",
        "f 1\n2\nf 2\nf 3\n7\nf 4\nh 5\n10\nh 6\nf 7\n14\nf 8\nf 9\n"
        "10\n9\nf 10\n");
    assert_codegen_out("park_hoist_fstring_hole",
                       "s 1\nf 2\ns 3\nf 4\ns 5\na 1 b 2 c 3 d 4 e 5\n");
    assert_codegen_out(
        "park_hoist_conditions",
        "f 1\nf 2\nelif\nf 9\nthen\nf 0\nbody 1\nf 1\nf 2\nbody 3\n"
        "f 3\nf 1\nj 0\nj 1\nf 3\nfour\n");
    assert_codegen_out(
        "park_hoist_short_circuit",
        "False\nf 2\nTrue\nTrue\nf 0\nFalse\nf 4\nf -5\nf 6\nyes\n"
        "False\nTrue\n");
    assert_codegen_out(
        "park_hoist_operand_order",
        "102\n202 201 201\ntag a\nf 1\ntag bc\n4\nlist d\nf 2\nTrue\n"
        "list f\nf 3\ntag e\nTrue\nf 4\ntag x\nf 5\nf 6\n"
        "[0, 8, 6] 6\nf 7\n");
    assert_codegen_out(
        "park_hoist_result_shapes",
        "mk 1\nmk 2\n3\nmk 3\nt3n4\nmk 5\n5 n6\nmk 6\n6 3\nmk 7\n-7\n"
        "mk 8\n4\nmk 9\n10\nuse 2 n1\nok 4\nbad -1\n");
    assert_codegen_out(
        "park_hoist_block_contexts",
        "<A1> <B2>\n12\nf 1\nf 1\nf 2\n4\nf 1\nf 2\n4\n4\n42\n7\n"
        "f 0\n2\nf 1\nf 9\n11\n");
    assert_codegen_out("park_hoist_method_on_later_struct", "get\nf 1\n2 1\n");
    assert_codegen_out("park_hoist_spawn_many_args",
                       "f 1\nf 2\nf 3\nf 4\nf 5\nf 6\n21\n");
    assert_codegen_out("park_hoist_faulting_literal_runs_first", "");
    assert_codegen_out("park_hoist_fault_stops_siblings", "f 1\n");
    assert_codegen_out("park_hoist_assign_base_effect",
                       "f 2\nmk\n2\nf 3\ntag i\n[0, 3]\n");
    assert_codegen_out("park_hoist_assign_base_fault", "f 1\n");
    assert_codegen_out("park_hoist_assign_index_fault", "f 1\nix 5\n");
    assert_codegen_out("park_hoist_dead_parking_task", "f 1\nf 2\n4\n4\n");
    assert_codegen_out("park_hoist_store_parking_target",
                       "s 7\nf 1\ns 9\nf 3\nf 5\ns 4\ns 8\nf 6\nmk 6\n"
                       "[0, 7, 0] {3: 9, 4: 5} 8\n");
    assert_codegen_out(
        "park_hoist_chain_tail",
        "f 3\n1\ns 5\ns 2\nFalse\ns 1\ns 2\nf 3\ns 4\nf 5\nTrue\n"
        "s 1\ns 2\nf 3\ns 0\nFalse\ns 1\nf 2\ns 2\nf 9\nTrue\n"
        "s 1\ns 2\nf 3\nthen\ns 1\ns 3\nf 1\nf 2\nTrue\n"
        "s 0\nf 3\ns 1\nf 4\ns 2\n");
    /* The parking value changes the field the store read first: 9 + 1. */
    assert_codegen_out("park_hoist_field_compound",
                       "f 2\nmk\nf 3\nix 1\nf 4\nf 0\nix 5\n"
                       "10 [15, 16]\n");
    assert_codegen_out("park_hoist_comprehension_element",
                       "f 0\nf 1\n[0, 1] 99\ns 3\ns 4\ns 3\ns 4\nf 4\n[8]\n"
                       "f 0\nf 1\nf 2\n2\nf 20\ns 0\nf 10\nf 21\ns 1\n"
                       "f 11\n{0: 10, 1: 11}\nf 0\nf 1\nf 2\n3\n");
    assert_codegen_out("park_hoist_comprehension_shapes",
                       "f 0\nf 1\nf 0\nf 1\n[[0, 1], [1, 2]]\nf 0\nf 1\nf 2\n"
                       "[0, 1, 5]\nf 0\nf 0\nf 1\n2\nf 0\nf 1\n0,1\n"
                       "[0, 1, 2]\nf 0\nf 2\n[0, 2]\nE 6\n");
    assert_codegen_out("park_hoist_expected_type",
                       "mk 1\nf 2\n3\nmk 3\nf 5\n7\nf 2\n");
    assert_codegen_out("park_hoist_bare_chan", "f 1\n");
    assert_codegen_out("park_hoist_bounded_chan", "f 1\n");
    assert_codegen_out("park_hoist_two_keywords",
                       "s 1\nf 3\n320\ns 4\nf 5\ns 6\n465\nf 1\ns 2\n"
                       "s 3\n132\nf 1\ns 2\nf 3\n231\n");
}

/* gitea #310: a hoisted park faults at its statement, not at its operand. */
static void
test_codegen_park_hoist_fault_position(void)
{
    assert_fault_position_msg("park_hoist_index_fault_position",
                              "print(ph19_f(1), [1][ph19_s(5)], ph19_f(2))",
                              "index out of range");
    assert_fault_position_msg("park_hoist_recv_fault_position",
                              "print(1, recv(ch))",
                              "recv() on a closed, drained channel");
}

/* A spawn-future name rebound in a Domain body lowers natively; a rebound
 * first child is still joined before the Domain is left. */
static void
test_spawn_future_rebind(void)
{
    assert_codegen_out("spawn_future_rebind",
                       "7 8\nbox199 199 w199\n3\nchild 2 done\n"
                       "owner awaits 2\nchild 1 done\nowner finished\n");
}

/* gitea #1396: a comprehension of a bare None into an optional / sum
 * element or value type, and a dict comprehension with by-reference values,
 * lower natively. */
static void
test_comp_none_slot(void)
{
    assert_codegen_out(
        "comp_none_slot",
        "3 [None, None, None]\n3 {1: None, 2: None, 3: None}\n"
        "[None, None, None]\n{\"1\": None, \"2\": None, \"3\": None}\n"
        "[None, None]\n[None, None, None] {1: None, 2: None, 3: None}\n"
        "[None, None, None] [None, None, None] {1: None, 2: None, 3: None}\n"
        "[None, 5, None] {1: None, 2: 6, 3: None}\nsq 1\nsq 2\nsq 3\n4\n"
        "{\"1\": [1, 1], \"2\": [2, 2], \"3\": [3, 3]}\n3\n"
        "{1: [1, \"a\"], 2: [2, \"a\"], 3: [3, \"a\"]}\n"
        "{1: {1: 1}, 2: {2: 2}, 3: {3: 3}}\n3\n");
}

/* gitea #1216 / #1278: a comprehension or a parking call as a TYPE-callee
 * constructor's argument, and a `!` nested in a call's argument, are bound
 * ahead of their statement in every block context, left to right. */
static void
test_codegen_park_hoist_ctor_and_tryprop_args(void)
{
    assert_codegen_out("anf_type_ctor_args",
                       "6\n3\nmk 4\n5\ntag l\ntag l\n2 2\ntag left\nmk 7\n"
                       "6\n11\n7\nmk 2\n6\n6\n");
    assert_codegen_out("anf_nested_tryprop_args",
                       "src 2\n3\none 2\n2\nsrc 3\n2\ntag left\none 2\n6\n"
                       "one 2\nnested 2\none 2\nparked 4\none 2\ndom 4\nsrc 2\n"
                       "one 2\n104\none 1\none 2\ngen 4\nsrc 2\nok 2\nsrc -3\n"
                       "bad -3\none 1\none 3\n4\n");
    assert_codegen_out("field_store_tryprop",
                       "pick 3\n6 n4 5\npick 6\n12\n8\npick 2\n4\npick 6\n"
                       "12\n12\npick -1\nbad -1 12\npick 8\npick 5\n10 16\n");
    assert_codegen_out(
        "subscript_store_tryprop",
        "val 1\nkey 2\nval 3\nkey 3\nval 4\nplain 4\nplain 5\n"
        "key 5\n{1: 10, 2: 5, 3: 30, 4: 40, 5: 5}\nval 6\nskey 7\n"
        "val 8\nskey 8\n{\"a\": 60, \"s7\": 7, \"s8\": 80}\nval 1\n"
        "key 1\nval 2\nkey 2\nval 3\nplain 3\n"
        "[10, 7, 20, 30, 0, 0]\nval 1\nkey 1\nval 2\nkey 2\n"
        "10 7 20\nval 10\nkey 10\nval 11\nkey 11\nval 1\nkey 4\n"
        "val 12\nkey 12\n8 [10, 7, 20, 30, 10, 0]\nval 20\nkey 20\n"
        "200\nval 22\nkey 21\n10\nval 99\nkey -1\nlost key -1 10\n"
        "val -2\nlost val -2 10\nval -4\nboth bad -4 10\nval 40\n"
        "key 40\nval 5\n50 12\n12\nkey 50\nval 3\nval 7\nval 70\n"
        "key 50\n13\nkey -6\nval 7\ndomain left -6 13\nkey 51\n"
        "val -7\nval 7\ndomain left -7 14\n");
    assert_codegen_out("anf_nested_tryprop_conds",
                       "one 5\npick 7\none 1\npick 9\none 200\npick 201\n"
                       "one -1\nbad -1\none 3\none 2\none 1\none 0\n"
                       "one -1\nbad -1\none 7\nloop 0\n");
}

/* A `!` result as a `match` subject (`match f()!:`) is bound to a temp in
 * every block context: under while/if/else/for, a match arm and a method
 * body; in a task that parks, over a parking callee, after and inside a
 * select arm, in a Domain body (over a plain and a parking callee) and in a
 * `with open(...)` block; each on a value and on a failure the `!`
 * propagates. */
static void
test_codegen_park_hoist_match_subject_bang(void)
{
    assert_codegen_out("match_subject_bang_blocks",
                       "v2\nnone\nbad -4\n"
                       "ten\n20\nother\n1\n"
                       "for v0\nfor none\nfor v0\nfor none\nbad -1\n"
                       "v4\nnothing\nbad -2\n");
    assert_codegen_out("match_subject_bang_parks",
                       "p v2\nslow v2\n2\narm v2\nsel v2\n2\n"
                       "dom v2\ndom slow v4\n2\nfile v2\n2\n"
                       "p none\nslow none\n3\nbad -3\n"
                       "dom none\ndom slow none\n3\nfile none\n3\n"
                       "bad -1\nbad -1\nbad -1\nbad -1\n");
}

/* A `!` result at the root of an `if`/`elif`/`while` condition or a `for`
 * iterable is bound to a temp in every block context (a `while`'s re-run on
 * each pass, over a callee whose answer changes from pass to pass, and on a
 * `continue`), and a `match` over a None-typed `!` result runs it and picks
 * its arm (an or-pattern, a guard that falls through, a `continue` in an
 * arm, no arm taken); a lazy generator's `!` stays in its `for` head, pulled
 * per pass; on a value and on a failure the `!` propagates. */
static void
test_codegen_park_hoist_branch_head_bang(void)
{
    assert_codegen_out("branch_head_bang_blocks",
                       "elif even\nsix\nleft 11\nx 0\nx 1\nx 2\nx 3\n"
                       "checked 4\nbig none\n11\nelif even\nbad -10\n"
                       "bad -2\nin 0\neven 2\nin 0\nin 1\n1\nm 1\n"
                       "checked 0\nchecked\nm 3\nbad -1\n"
                       "pull 0\nuse 0\npull 1\nuse 1\nchecked 1\nguard a\n"
                       "or arm\nchecked 2\nguard a\nguard b\nchecked 3\n"
                       "guard a\nguard b\nlast 3\nchecked 2\n2\n"
                       "pull 0\nuse 0\npull 1\nuse 1\nbad 2\n"
                       "checked 2\n102\nbad -2\n");
    assert_codegen_out("branch_head_bang_parks",
                       "p even\np x 0\np x 1\np checked\n10\n13\n"
                       "dom even\ndom x 0\ndom x 1\ndom x 0\ndom x 1\n"
                       "dom checked\n5\nfile checked\n2\n"
                       "p slow even\np x 0\np x 1\np x 2\np checked\n6\n"
                       "13\ndom odd\ndom x 0\ndom x 1\ndom x 2\ndom x 0\n"
                       "dom x 1\ndom x 2\ndom checked\n6\nfile checked\n3\n"
                       "bad -1\nbad -1\nbad -1\nbad -1\n");
}

/* gitea #310: the positions the hoist cannot order. A decline, never a
 * reordering; each still runs on the VM. */
static void
test_codegen_park_hoist_declines(void)
{
    assert_codegen_value("park_hoist_ternary_arm", 1);
    assert_codegen_value("park_hoist_nested_refusal", 1);
    assert_codegen_value("park_hoist_refusal_under_and", 0);
    assert_codegen_gate_declines("park_hoist_generic_ctor_declines", 2);
    assert_codegen_gate_declines("park_hoist_generic_ctor_lambda_declines", 1);
}

/* A sync call to a parking task bound to a name of a wider type converts
 * its result as any binding does: int into float, a variant into its sum or
 * protocol, T into T | None or T ! E; at the task top, through a parking
 * method, and in a loop, a branch, a match arm and a Domain body
 * (163_park_bind_converts.velo). */
void
test_codegen_park_bind_converts(void)
{
    assert_codegen_out("park_bind_converts_top", "1.5 2.5\nC6 C7\n8 9\n"
                                                 "N10 N11\nok 12\n6.5\n");
    assert_codegen_out("park_bind_converts_nested",
                       "2\n2.5 C4\n3.5\n4.5 C10\n");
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
    RUN_TEST(test_pysmall_float_mod);
    RUN_TEST(test_pysmall_float_mod_zero_faults);
    RUN_TEST(test_pysmall_shared_float_mod);
    RUN_TEST(test_pysmall_with_two_items);
    RUN_TEST(test_pysmall_in_tuple_range);
    RUN_TEST(test_pysmall_loop_else);
    RUN_TEST(test_pysmall_tuple_order);
    RUN_TEST(test_pysmall_walrus);
    RUN_TEST(test_pysmall_walrus_yield);
    RUN_TEST(test_pysmall_positional_only);
    RUN_TEST(test_pysmall_call_spread);
    RUN_TEST(test_pysmall_posonly_rewrites);
    RUN_TEST(test_pysmall_print_sep_end);
    RUN_TEST(test_pysmall_divmod);
    RUN_TEST(test_pysmall_round_nd);
    RUN_TEST(test_pysmall_round_nd_order);
    RUN_TEST(test_pysmall_int_base);
    RUN_TEST(test_pysmall_radix_text);
    RUN_TEST(test_pysmall_exit);
    RUN_TEST(test_pysmall_assert);
    RUN_TEST(test_pysmall_input);
    RUN_TEST(test_pysmall_param_positional_only);
    RUN_TEST(test_pysmall_taskdecl_type_params);
    RUN_TEST(test_pysmall_unary_plus);
    RUN_TEST(test_pysmall_is_none);
    RUN_TEST(test_pysmall_print_sep_end_ctx);
    RUN_TEST(test_pysmall_print_sep_fault);
    RUN_TEST(test_pysmall_chain_mixed);
    RUN_TEST(test_pysmall_chain_order);
    RUN_TEST(test_pysmall_chain_kinds);
    RUN_TEST(test_pysmall_chain_in_range);
    RUN_TEST(test_boolops_bitops);
    RUN_TEST(test_lower_await_units);
    RUN_TEST(test_lower_await_left_sibling_faults);
    RUN_TEST(test_lower_kwonly_params);
    RUN_TEST(test_lower_await_fault_view_declines);
    RUN_TEST(test_lower_comp_args);
    RUN_TEST(test_lower_comp_fault);
    RUN_TEST(test_lower_none_locals);
    RUN_TEST(test_lower_match_split);
    RUN_TEST(test_lower_match_value_first);
    RUN_TEST(test_lower_match_seq_ok_half);
    RUN_TEST(test_lower_optional_value_patterns);
    RUN_TEST(test_lower_gen_for_iterable);
    RUN_TEST(test_lower_comp_expected_elem);
    RUN_TEST(test_lower_comp_multi_for_expected_elem);
    RUN_TEST(test_lower_comp_reads_target);
    RUN_TEST(test_lower_generic_chan);
    RUN_TEST(test_lower_comp_tuple_targets);
    RUN_TEST(test_lower_genexp_args);
    RUN_TEST(test_pyunpack);
    RUN_TEST(test_pykwctor);
    RUN_TEST(test_pykwctor_empty_container_defaults);
    RUN_TEST(test_pykwctor_set_brace_default);
    RUN_TEST(test_pykwctor_task_value_default);
    RUN_TEST(test_pykwctor_task_value_default_unread);
    RUN_TEST(test_pykwctor_enum_default);
    RUN_TEST(test_pyenum_text);
    RUN_TEST(test_pyenum_name_value);
    RUN_TEST(test_pyenum_order);
    RUN_TEST(test_pyenum_format);
    RUN_TEST(test_pyenum_order_selfcmp_hidden);
    RUN_TEST(test_pyproperty);
    RUN_TEST(test_pystaticmethod);
    RUN_TEST(test_lower_multi_for);
    RUN_TEST(test_lower_comp_over_generator);
    RUN_TEST(test_lower_comp_return_in_parking_task);
    RUN_TEST(test_arg_order_task_keywords);
    RUN_TEST(test_arg_order_other_call_forms);
    RUN_TEST(test_assign_order);
    RUN_TEST(test_spawn_copy_point);
    RUN_TEST(test_codegen_park_hoist);
    RUN_TEST(test_codegen_park_hoist_fault_position);
    RUN_TEST(test_codegen_park_hoist_declines);
    RUN_TEST(test_codegen_park_hoist_ctor_and_tryprop_args);
    RUN_TEST(test_protocol_refusal_spawn_arg);
    RUN_TEST(test_protocol_refusal_chan_elem);
    RUN_TEST(test_protocol_refusal_chan_reply);
    RUN_TEST(test_protocol_refusal_await);
    RUN_TEST(test_protocol_refusal_deepcopy);
    RUN_TEST(test_spawn_future_rebind);
    RUN_TEST(test_comp_none_slot);
    RUN_TEST(test_codegen_park_hoist_match_subject_bang);
    RUN_TEST(test_codegen_park_hoist_branch_head_bang);
    RUN_TEST(test_codegen_park_bind_converts);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
