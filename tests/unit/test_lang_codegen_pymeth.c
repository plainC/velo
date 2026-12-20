/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_pymeth.c
 * @brief The Python str, list, dict and set methods (gitea #1270, #1271):
 *        both backends agree and print the ABSOLUTE text below
 *        (tests/lang_cases/codegen/91_pymeth.velo, 92_pylist.velo,
 *        94_pykeyed.velo, 97_pyitems.velo, 98_pyprelude.velo and
 * 99_pyformat.velo spell each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* strip/lstrip/rstrip, with and without a character set. */
void
test_pymeth_str_trim(void)
{
    assert_codegen_out(
        "pymeth_str_trim",
        "[Hello, World]\n[Hello, World  \n]\n[  \t Hello, World]\n"
        "[hi] [hixx] [xxhi]\n[c]\n[h] [\xc3\xa9x]\n[h\xc3\xa9]\n[\xc3\xa9] "
        "[x\xc3\xa9] [\xc3\xa9x]\n[] []\n");
}

/* rfind, count, index, rindex; a miss in index/rindex faults. */
void
test_pymeth_str_search(void)
{
    assert_codegen_out("pymeth_str_search", "4 -1 3 0\n2 4 0 1\n4 7 0 10\n");
    assert_fault_position_msg_after("pymeth_str_index_fault",
                                    "print(h.index(\"z\"))", "2\n",
                                    "substring not found");
    assert_fault_position_msg_after("pymeth_str_rindex_fault",
                                    "print(h.rindex(\"z\"))", "3\n",
                                    "substring not found");
}

/* removeprefix / removesuffix. */
void
test_pymeth_str_affix(void)
{
    assert_codegen_out("pymeth_str_affix", "llo Hello Hel [] Hello Hello\n");
}

/* title / capitalize / swapcase / islower / isupper (ASCII). */
void
test_pymeth_str_case(void)
{
    assert_codegen_out("pymeth_str_case",
                       "Hello World They'Re 3Rd\nHello||3abc\nhELLO wORLD\n"
                       "True False False True False\n"
                       "True False False True False\n");
}

/* find(sub, start) and replace(old, new, count). */
void
test_pymeth_str_find_replace_n(void)
{
    assert_codegen_out("pymeth_str_find_replace_n",
                       "4 4 -1 7 -1 0\na;b;a,b a,b,a,b a;b;a;b ab,a,b\n");
}

/* ljust / rjust / center / zfill, and the fill fault. */
void
test_pymeth_str_justify(void)
{
    assert_codegen_out(
        "pymeth_str_justify",
        "[hi   ] [   hi] [  hi ] [  hi  ] [ abc  ]\n"
        "[hi***] [\xc3\xa9\xc3\xa9\xc3\xa9hi] [---hi--] [hi] [hi]\n"
        "[xx\xc3\xa9] [\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9]\n"
        "00042 -00042 +007 000 abc -00\n");
    assert_fault_position_msg_after(
        "pymeth_str_justify_fault", "print(h.ljust(5, \"ab\"))", "hi**\n",
        "the fill character must be exactly one character");
}

/* `n * s`: same as `s * n`, operands in source order. */
void
test_pymeth_str_repeat_left(void)
{
    assert_codegen_out("pymeth_str_repeat_left",
                       "n\nababab xyxy zzz []\ncount\nstr\nabab\n");
}

/* split / rsplit with a maxsplit. */
void
test_pymeth_str_split_n(void)
{
    assert_codegen_out(
        "pymeth_str_split_n",
        "[\"a\", \"b\", \"\", \"c\", \"\"] [\"a\", \"b\", \",c,\"] "
        "[\"a,b,,c,\"] [\"a\", \"b\", \"\", \"c\", \"\"] "
        "[\"a\", \"b\", \"\", \"c\", \"\"]\n"
        "[\"a\", \"b\", \"\", \"c\", \"\"] [\"a,b,\", \"c\", \"\"] "
        "[\"a,b,,c,\"] [\"a\", \"b\", \"\", \"c\", \"\"] "
        "[\"a\", \"b\", \"\", \"c\", \"\"]\n"
        "[\"a\", \"\"] [\"\", \"a\"] [\"\"] [\"\", \"\"] "
        "[\"a--b\", \"c\"]\n");
    assert_fault_position_msg_after(
        "pymeth_str_rsplit_empty_sep_fault",
        "print(idstr(\"a,b\").rsplit(idstr(\"\"), 1))", "[\"a\", \"b\"]\n",
        "the separator must not be empty");
}

/* The batch-B methods in the same block contexts. */
void
test_pymeth_str_b_contexts(void)
{
    assert_codegen_out("pymeth_str_b_contexts",
                       "00042\n1\narm\n[\"a..|\", \"bc.|\"]\n"
                       "[\"baba\", \"cbcb\"]\n***hi**\n");
}

/* The new str methods in a method, a loop, a match arm, a comprehension, a
 * spawned task and a Domain body. */
void
test_pymeth_str_contexts(void)
{
    assert_codegen_out("pymeth_str_contexts",
                       "ab_c\n2\narm\n[\"Ab\", \"Cd\"]\nHello There\n");
}

/* reverse, clear, sort, sort(reverse=True) and pop(i) over every element type
 * sort orders, the empty and one-element lists included. */
void
test_pylist_inplace(void)
{
    assert_codegen_out(
        "pylist_inplace",
        "[2, 4, 5, 2, -1, 3]\n[-1, 2, 2, 3, 4, 5]\n[5, 4, 3, 2, 2, -1]\n"
        "5 -1 3 [4, 2, 2]\n2 4 [2]\n[] 0\n[7]\n[-1.5, 0, 2.5, 3.25]\n"
        "[3.25, 2.5, 0, -1.5]\n"
        "[\"\", \"apple\", \"apple\", \"fig\", \"pear\", \"\xc3\xa9\"]\n"
        "[\"\xc3\xa9\", \"pear\", \"fig\", \"apple\", \"apple\", \"\"]\n"
        "[\"a\", \"b\", \"c\"]\n[False, True, True]\n[True, True, "
        "False]\n[]\n");
}

/* pop(i) of an empty list and of a position that misses fault at the call. */
void
test_pylist_pop_faults(void)
{
    assert_fault_position_msg_after("pylist_pop_empty_fault",
                                    "print(xs.pop(0))\n    return 0", "1\n",
                                    "pop(): the list is empty");
    assert_fault_position_msg_after("pylist_pop_range_fault",
                                    "print(xs.pop(-2))", "2\n",
                                    "pop(): the index is out of range");
}

/* A mutator whose operand faulted does not run on the zero default, as on
 * the VM (gitea #1388); one test per family so each is teeth-checkable. */
void
test_pymut_append_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_append_faulting_arg",
                                    ".append(xs[5])", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_insert_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_insert_faulting_arg",
                                    ".insert(0, xs[5])", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_set_add_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_set_add_faulting_arg", ".add(xs[5])",
                                    "{3, 1}\n", "index out of range");
}

void
test_pymut_setdefault_after_fault(void)
{
    assert_fault_position_msg_after("pymut_setdefault_after_fault",
                                    "t = (xs[5], d.setdefault(7, 5))",
                                    "{1: 1}\n", "index out of range");
}

void
test_pymut_setdefault_str_value_after_fault(void)
{
    assert_fault_position_msg_after(
        "pymut_setdefault_str_value_after_fault",
        "n = (xs[5], len(d.setdefault(\"z\", \"v\")))", "{\"a\": \"b\"}\n",
        "index out of range");
}

void
test_pymut_setdefault_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_setdefault_faulting_arg",
                                    "t = d.setdefault(7, xs[5])", "{1: 1}\n",
                                    "index out of range");
}

void
test_pymut_shared_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_shared_faulting_arg",
                                    ".append(xs[5])", "2 1\n",
                                    "index out of range");
}

void
test_pymut_shared_store_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_shared_store_faulting_arg",
                                    "[2] = xs[5]", "1 1\n",
                                    "index out of range");
}

void
test_pymut_shared_update_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_shared_update_faulting_arg",
                                    "[1] *= xs[5]", "1 1\n",
                                    "index out of range");
}

/* Plain Dict/List stores, extend and `+=` skip the write once an operand
 * faulted, as the VM does. */
void
test_pymut_dict_store_faulting_value(void)
{
    assert_fault_position_msg_after("pymut_dict_store_faulting_value",
                                    "[7] = xs[5]", "{1: 1}\n",
                                    "index out of range");
}

void
test_pymut_dict_store_faulting_key(void)
{
    assert_fault_position_msg_after("pymut_dict_store_faulting_key",
                                    "[xs[5]] = 4", "{1: 1}\n",
                                    "index out of range");
}

void
test_pymut_list_store_faulting_value(void)
{
    assert_fault_position_msg_after("pymut_list_store_faulting_value",
                                    "[0] = xs[5]", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_list_store_faulting_index(void)
{
    assert_fault_position_msg_after("pymut_list_store_faulting_index",
                                    "[xs[5]] = 4", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_list_extend_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_list_extend_faulting_arg",
                                    ".extend([xs[5]])", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_list_iadd_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_list_iadd_faulting_arg",
                                    "s += [xs[5]]", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_store_after_park(void)
{
    assert_fault_position_msg_after("pymut_store_after_park", "r = await t",
                                    "{1: 1}\n", "awaited task failed");
}

void
test_pymut_store_in_method(void)
{
    assert_fault_position_msg_after("pymut_store_in_method", "[0] = xs[5]",
                                    "[3, 1]\n", "index out of range");
}

void
test_pymut_list_mul_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_list_mul_faulting_arg",
                                    "[0] *= xs[5]", "[3, 1]\n",
                                    "index out of range");
}

void
test_pymut_dict_mul_faulting_arg(void)
{
    assert_fault_position_msg_after("pymut_dict_mul_faulting_arg",
                                    "[1] *= xs[5]", "{1: 1}\n",
                                    "index out of range");
}

/* A pop after a fault latched earlier in the same expression leaves the list
 * alone, as the VM does. */
void
test_pylist_pop_after_fault(void)
{
    assert_fault_position_msg_after("pylist_pop_after_fault",
                                    "t = (xs[5], s.pop())", "[3, 1, 2]\n",
                                    "index out of range");
    assert_fault_position_msg_after("pylist_pop_at_after_fault",
                                    "t = (xs[5], s.pop(0))", "[3, 1, 2]\n",
                                    "index out of range");
    assert_fault_position_msg_after("pylist_remove_after_fault",
                                    ".remove(xs[5])", "[0, 1]\n",
                                    "index out of range");
    assert_fault_position_msg_after("pylist_set_remove_after_fault",
                                    ".remove(xs[5])", "{0, 1}\n",
                                    "index out of range");
}

/* A sort in a loop returns its scratch to the arena, so 3000 sorts of a
 * 100000-element list stay flat (800 KB each otherwise, over the child cap). */
void
test_pylist_sort_loop_flat(void)
{
    assert_codegen_out("pylist_sort_loop_flat", "0 100002\n");
}

/* index, count and remove over every element type with an `==`; a miss in
 * index or remove faults at the call. */
void
test_pylist_search(void)
{
    assert_codegen_out(
        "pylist_search",
        "1 4 2 0\n[3, 2, 1, 5]\n[3, 2, 1] 3\n1 2 2 0\n0\n[-0, 3, 2.5]\n"
        "1 2 3 0\n[\"bc\", \"a\", \"\xc3\xa9\"]\n1 2 0\n[\"y\", \"x\"]\n"
        "2 1\n[True, True]\n1 2\n2\n2 2\n{2}\n");
    assert_fault_position_msg_after("pylist_index_fault", "print(xs.index(7))",
                                    "1\n",
                                    "index(): the element is not in "
                                    "the list");
    assert_fault_position_msg_after("pylist_remove_fault", ".remove(\"zz\")",
                                    "[\"b\"]\n",
                                    "remove(): the element is not in the list");
}

/* The search methods in a struct method, a loop, a match arm, a callee's mut
 * parameter, a comprehension and a Domain body. */
void
test_pylist_search_contexts(void)
{
    assert_codegen_out("pylist_search_contexts",
                       "1 [\"p\", \"r\"]\n3 [5, 6]\n[5]\n[2, 1, 0]\n2\n");
}

/* A char fill for ljust, rjust and center, a multi-byte one included. */
void
test_pymeth_str_char_fill(void)
{
    assert_codegen_out("pymeth_str_char_fill",
                       "ab*** ---ab ..ab..\n\xc3\xa9\xc3\xa9\xc3\xa9"
                       "ab\xc3\xa9\xc3\xa9 \xc3\xa9\xe2\x86\x92"
                       "\xe2\x86\x92\nab*** \xc3\xa9\xc3\xa9"
                       "ab\xc3\xa9\xc3\xa9\n==hi==\n[\"0001\", \"0022\"]\n");
}

/* `xs + ys`, `xs * n`, `n * xs`, `xs += ys` and `xs *= n`: a fresh list that
 * aliases neither operand (mutating the result leaves both inputs alone), an
 * empty one for a count of zero or below. */
void
test_pylist_operators(void)
{
    assert_codegen_out(
        "pylist_operators",
        "[1, 2] [3] [100, 2, 3, 9]\n[1, 2] [7, 2, 1, 2, 1, 2] [3, 3] [] [] "
        "[1, 2]\n[[1, 7], [2], [1, 7], [2]]\n"
        "[\"x\", \"y\", \"z\", \"x\", \"y\", \"z\"] [\"x\", \"y\", \"z\", "
        "\"x\", "
        "\"y\", \"z\"]\n[] 0\n[1.5, 1.5, 2]\n[\"a\", \"b\", \"a\", \"b\"] 4\n"
        "[True, True, True, True]\n[1, 2, 1, 2, 1, 2, 1, 2]\n");
}

/* An empty list repeated by a huge count is empty at once. */
void
test_pylist_repeat_huge_empty(void)
{
    assert_codegen_out("pylist_repeat_huge_empty", "0 0\n");
}

/* The operands evaluate left to right, `n * xs` included. */
void
test_pylist_operators_order(void)
{
    assert_codegen_out("pylist_operators_order",
                       "a\nb\n[1, 2]\nc\nd\n[1, 1]\ne\nf\n[3, 3]\n");
}

/* The list operators in a struct method, a loop, a match arm, a
 * comprehension, a callee's mut parameter and a Domain body. */
void
test_pylist_operators_contexts(void)
{
    assert_codegen_out("pylist_operators_contexts",
                       "[1, 2, 3] [1, 2] [1, 2, 3, 0] [1, 2, 3]\n[1, 2, 1, 2]\n"
                       "[0, 1, 1, 2, 2, 2]\narm\n[[1, 1], [2, 2]]\n3\n");
}

/* The receiver then the arguments in source order; a nested list sorts in
 * place. */
void
test_pylist_order_of_evaluation(void)
{
    assert_codegen_out("pylist_order_of_evaluation",
                       "i\n2\nj\nrows\n[[1, 2, 3], [8, 9]]\n");
}

/* A struct method, a loop, a match arm, a callee's mut parameter, a spawned
 * task and a Domain body. */
void
test_pylist_contexts(void)
{
    assert_codegen_out("pylist_contexts",
                       "[9, 4] 2 [9, 4]\n[2, 1, 3]\n[3, 2, 1]\n[]\n4\n");
}

/* discard, pop and clear on a Set of int, str and a struct key (the probe
 * counts are the VM's, hash and eq each saying when they run). */
void
test_pykeyed_set(void)
{
    assert_codegen_out("pykeyed_set",
                       "{5, 9}\n9 {5}\nset() 0\n{4}\nc {\"b\"}\nset()\n"
                       "hash 1\nhash 2\nhash 4\neq 2 4\nhash 2\neq 2 2\n"
                       "hash 8\neq 4 8\n2\n4\n1\n0\n");
}

/* pop(k), pop(k, default), popitem and clear on a Dict of str, int and a
 * struct key, over int, float, struct, str and List values. */
void
test_pykeyed_dict(void)
{
    assert_codegen_out(
        "pykeyed_dict",
        "2 {\"a\": 1, \"c\": 3}\n-1 {\"a\": 1, \"c\": 3}\n1 {\"c\": 3}\n"
        "[\"q\", 7] {\"c\": 3}\n{} 0\n{\"again\": 1}\n"
        "2.5 0.25 {1: 1.5, 3: 3.5}\n[3, 3.5] {1: 1.5}\n10 -1 1\n20\n"
        "hash 1\nhash 2\nhash 1\neq 1 1\none 1\nhash 5\nnone 1\n2 two 0\n"
        "[1, 2] [0] {\"y\": [3]}\ny [3]\n[3, 30] 3 30 {1: 10, 2: 20}\n"
        "2 20 {1: 10}\n");
}

/* An empty set's pop, a missing key's pop and an empty dict's popitem fault
 * at the call, each with its own text. */
void
test_pykeyed_faults(void)
{
    assert_fault_position_msg_after("pykeyed_pop_empty_set_fault",
                                    "print(s.pop())\n    return 0", "1\n",
                                    "pop(): the set is empty");
    assert_fault_position_msg_after("pykeyed_pop_missing_fault",
                                    "print(d.pop(\"a\"))\n    return 0", "1\n",
                                    "key not found");
    assert_fault_position_msg_after(
        "pykeyed_popitem_empty_fault", "print(d.popitem())\n    return 0",
        "[1, \"x\"]\n", "popitem(): the dict is empty");
    assert_fault_position_msg_after("pykeyed_clear_in_loop_fault",
                                    "for k in d:", "1\n",
                                    "dictionary changed size during iteration");
}

/* The receiver, the key and the default evaluate left to right. */
void
test_pykeyed_order_of_evaluation(void)
{
    assert_codegen_out("pykeyed_order_of_evaluation",
                       "dict\nk\ndefault\n10\ndict\nk\ndefault\n5\nset\nx\n"
                       "{1, 3}\n");
}

/* A struct method, a loop, a match arm, a comprehension, a callee's mut
 * parameter, a spawned task and a Domain body. */
void
test_pykeyed_contexts(void)
{
    assert_codegen_out("pykeyed_contexts",
                       "2 0 {\"a\": 1, \"c\": 3} {\"a\", \"c\"}\n"
                       "5 {\"a\": 1} {\"a\"}\n1 {} set()\n1\n2\n3\n304 {}\n"
                       "gone\n[3, 2] {1}\n0\n[\"q\", 2] {\"p\": 1}\n");
}

/* popitem inside a generator step; a set pop after a faulted operand does
 * not run (the deferred print sees the set untouched). */
void
test_pykeyed_generator_and_fault(void)
{
    assert_codegen_out("pykeyed_generator_context", "3\n2\n1\n");
    assert_fault_position_msg_after("pykeyed_set_pop_after_fault",
                                    "t = (xs[5], s.pop())", "{1, 2}\n",
                                    "index out of range");
}

/* d.items() over every key and value shape, a snapshot, struct members and
 * the evaluation order of the receiver. */
void
test_pyitems(void)
{
    assert_codegen_out(
        "pyitems_basic",
        "[\"a\", 1]\n[\"b\", 2]\n[\"c\", 3]\na 1\nb 2\nc 3\n"
        "[[\"a\", 1], [\"b\", 2], [\"c\", 3]] 3 b 3\n3 x 1\n1 y 2\n"
        "[[2, 0.5], [1, 1.5]]\np [1, 2] 2\nq [] 0\n2 two\n1 one\n0 []\n6\n");
    assert_codegen_out("pyitems_snapshot",
                       "[[\"a\", 1], [\"b\", 2]]\n"
                       "[[\"a\", 10], [\"b\", 20], [\"a!\", 1], [\"b!\", 2]]\n"
                       "[[\"a\", 1], [\"b\", 2]] []\n");
    assert_codegen_out("pyitems_struct_members", "1 1\n2 2\n1 9\n50 50\n");
    assert_codegen_out("pyitems_generic_containers", "3 1\nTrue False\n");
    assert_codegen_out("pyitems_order_of_evaluation", "mk\nz 26\ny 25\n");
}

/* A struct method, a generator, a match arm, a comprehension, a callee, a
 * spawned task and a Domain body. */
void
test_pyitems_contexts(void)
{
    assert_codegen_out(
        "pyitems_contexts",
        "3\n[\"x\", 7]\n[\"y\", 8]\none\n[\"k\"]\n1\n[[1, 2]]\n");
}

/* partition / rpartition and the tuple affixes: prelude helpers reached by a
 * checker rewrite. A runtime-empty separator faults inside the prelude with
 * Python's words. */
void
test_pyprelude_str(void)
{
    assert_codegen_out("pypart_basic", "key = value=x\n"
                                       "key=value = x\n"
                                       "[\"key=value=x\", \"\", \"\"]\n"
                                       "[\"\", \"\", \"key=value=x\"]\n"
                                       "[\"\", \"=\", \"\"]\n"
                                       "[\"\", \"\", \"\"]\n"
                                       "[\"\", \"\", \"\"]\n"
                                       "[\"x\", \"=\", \"\"]\n"
                                       "[\"\", \"=\", \"x\"]\n"
                                       "[\"a\", \"--\", \"b--c\"]\n"
                                       "[\"a--b\", \"--\", \"c\"]\n"
                                       "[\"é\", \"=\", \"ü\"]\n"
                                       "[\"\", \"aa\", \"a\"]\n"
                                       "[\"a\", \"aa\", \"\"]\n"
                                       "value=x 9\n");
    assert_codegen_out("pypart_eval_order", "r\n"
                                            "sep\n"
                                            "[\"a\", \":\", \"b\"]\n"
                                            "r\n"
                                            "sep\n"
                                            "[\"a\", \":\", \"b\"]\n");
    assert_codegen_out("pyaffix_tuple", "True False\n"
                                        "True False\n"
                                        "True False\n"
                                        "prefixes\n"
                                        "True\n"
                                        "True False\n"
                                        "True False True\n"
                                        "True False\n"
                                        "True True\n");
}

void
test_pyprelude_partition_fault(void)
{
    /* Named at the caller's statement: a prelude body is frameless. */
    assert_fault_position_msg_after("pypart_empty_sep_fault",
                                    "print(\"a\".partition(s))", "before\n",
                                    "empty separator");
}

/* sort(key=, reverse=), a sort over elements that order by `<`, and
 * sorted(xs, key=, reverse=). */
void
test_pyprelude_sort(void)
{
    assert_codegen_out(
        "pysort_key",
        "[\"fig\", \"pear\", \"kiwi\", \"plum\", \"date\", \"apple\"]\n"
        "[\"apple\", \"pear\", \"kiwi\", \"plum\", \"date\", \"fig\"]\n"
        "[\"plum\", \"pear\", \"kiwi\", \"fig\", \"date\", \"apple\"]\n"
        "k plum\n"
        "k pear\n"
        "k kiwi\n"
        "k fig\n"
        "k date\n"
        "k apple\n"
        "[\"fig\", \"plum\", \"pear\", \"kiwi\", \"date\", \"apple\"]\n"
        "[0, -1, 2, -3, 4, 5, -5]\n"
        "[5, 4, 2, 0, -1, -3, -5]\n"
        "[2.5, 0.5, -1.5]\n"
        "[[1, \"z\"], [2, \"b\"], [2, \"a\"]]\n"
        "[[1, \"z\"], [2, \"a\"], [2, \"b\"]]\n"
        "[]\n"
        "[\"a\"]\n");
    assert_codegen_out("pysort_struct", "0v 1y 1w 2x 2z\n"
                                        "2x 2z 1y 1w 0v\n"
                                        "0v 1w 2x 1y 2z\n"
                                        "0v 1w 1y 2x 2z\n"
                                        "2x 2z 1w 1y 0v\n"
                                        "[[1], [1, 9], [2], [2, 1]]\n"
                                        "[[2, 1], [2], [1, 9], [1]]\n"
                                        "[[1, 9], [2, 0], [2, 1]]\n");
    assert_codegen_out("pysort_contexts", "1 3\n"
                                          "3 1\n"
                                          "[\"ccc\", \"bb\", \"a\"]\n"
                                          "3\n"
                                          "False True\n"
                                          "3\n"
                                          "2\n"
                                          "1\n"
                                          "[\"pp\", \"q\"] =\n"
                                          "1|9\n"
                                          "[1, 2, 3] True\n");
    assert_codegen_out(
        "pysorted",
        "[-1, 0, 2, 3, 5] [3, -1, 2, 5, 0]\n"
        "[5, 3, 2, 0, -1] [0, -1, 2, 3, 5]\n"
        "[-1, 2, 5, 3, 0]\n"
        "k pear\n"
        "k fig\n"
        "k apple\n"
        "k kiwi\n"
        "[\"apple\", \"fig\", \"kiwi\", \"pear\"] [\"fig\", \"pear\", "
        "\"kiwi\", \"apple\"] [\"pear\", \"fig\", \"apple\", \"kiwi\"]\n"
        "[-1.5, 0.5, 2.5] [False, True, True]\n"
        "0v 1y 1w 2x 2z\n"
        "2x 2z 1y 1w 0v\n"
        "0v 1w 2x 1y 2z\n"
        "2x 2z 1y 1w 0v\n"
        "2x 1y 2z 1w 0v\n"
        "[[1, \"z\"], [2, \"a\"], [2, \"b\"]]\n"
        "[[2, 1], [2], [1, 9], [1]]\n"
        "xs\n"
        "rev\n"
        "[1, 2]\n"
        "[] [\"a\"] c\n");
    assert_codegen_out("pysorted_shadowed", "[1, 2, 3]\n");
}

/* List slice assignment (gitea #1270): a step-1 slice that resizes, the element
 * types, an extended slice, the operand order and the statement contexts. */
void
test_pyslice_assign(void)
{
    assert_codegen_out("pyslice_resize", "[1, 10, 20, 30, 4, 5, 6]\n"
                                         "[1, 7, 4, 5, 6]\n"
                                         "[1, 7, 8, 9, 4, 5, 6]\n"
                                         "[8, 9, 4, 5, 6]\n"
                                         "[8, 9, 4, 0]\n"
                                         "[8, 9, 4, 0, 5]\n"
                                         "[8, 9, 4, 6, 0, 5]\n"
                                         "[1, 2, 3]\n"
                                         "[1, 1, 2, 3]\n"
                                         "[3, 2, 1, 1, 2, 3]\n"
                                         "[42, 2, 1, 1, 2, 3]\n"
                                         "[42, 3]\n"
                                         "[1, 2]\n"
                                         "[1, 2]\n"
                                         "[3]\n");
    assert_codegen_out("pyslice_elements",
                       "[\"a\", \"x\", \"y\", \"z\", \"d\"]\n"
                       "[0.25, 0.75, 2.5, 3.5]\n"
                       "[\"a\", \"z\"]\n"
                       "[True, True, True, False]\n"
                       "[[0], [1, 2], [0]]\n"
                       "[[1], [2, 3]] 2\n");
    assert_codegen_out("pyslice_extended",
                       "[10, 1, 11, 3, 12, 5, 13, 7, 14, 9]\n"
                       "[10, -1, 11, 3, -2, 5, 13, -3, 14, 9]\n"
                       "[10, -1, 11, 3, 40, 5, 60, -3, 80, 9]\n"
                       "[9, 8, 7, 6, 5, 4, 3, 2, 1, 0]\n"
                       "[9, 8, 7, 6, 5, 4, 3, 9, 8, 7]\n"
                       "[9, 8, 7, 6, 5, 4, 3, 9, 8, 7]\n"
                       "[9, 8, 0, 5, 4, 3, 9, 8, 7]\n"
                       "[1, 9, 3, 4, 9, 6, 7]\n"
                       "[0, 9, 0, 4, 0, 6, 0]\n"
                       "[9, 2, 3]\n"
                       "[9, 2, 8]\n"
                       "[9, 2, 7]\n");
    assert_codegen_out("pyslice_order", "rhs\n"
                                        "lo\n"
                                        "hi\n"
                                        "step\n"
                                        "[1, 7, 4]\n"
                                        "rhs\n"
                                        "lo2\n"
                                        "hi2\n"
                                        "[7, 4]\n");
    assert_codegen_out("pyslice_contexts", "[0, 1, 3, 3]\n"
                                           "[1, 3, 3]\n"
                                           "[[1, 2, 3], [0, 6]]\n"
                                           "[0, 1, 2, 2, 0, 0]\n"
                                           "[9, 2, 2, 0, 0]\n"
                                           "[9, 2, 2, 0]\n"
                                           "[9, 100, 200, 2, 0]\n"
                                           "[5, 5, 100, 200, 2, 0]\n");
}

/* An extended slice of the wrong length, and a step that is zero at run
 * time, fault at the statement. */
void
test_pyslice_faults(void)
{
    assert_fault_position_msg_after(
        "pyslice_extended_len_fault", "[::2] = [0, 0]", "[9, 2, 9, 4, 9]\n",
        "attempt to assign sequence of size 2 to extended slice of size 3");
    assert_fault_position_msg_after(
        "pyslice_extended_empty_fault", "[2:1:2] = [5]", "[1, 2, 3]\n",
        "attempt to assign sequence of size 1 to extended slice of size 0");
    assert_fault_position_msg_after("pyslice_step_zero_fault", "[::k] = [1]",
                                    "3\n", "slice step cannot be zero");
}

/* `del xs[i]` and `del xs[a:b:k]` on a List (gitea #1270): every position and
 * bound form, the element types and the statement contexts. */
void
test_pydel_list(void)
{
    assert_codegen_out("pydel_huge_step", "[2, 3, 4]\n[2, 3]\n[1, 3, 4]\n");
    assert_codegen_out("pyslice_borrowed", "[1, 2, 5]\n0\n");
    assert_codegen_out("pydel_list", "[1, 2, 3, 4, 5, 6, 7, 8, 9]\n"
                                     "[1, 2, 3, 4, 5, 6, 7, 8]\n"
                                     "[1, 2, 5, 6, 7, 8]\n"
                                     "[2, 5, 6, 7, 8]\n"
                                     "[2, 5, 6]\n"
                                     "[2, 5, 6]\n"
                                     "[1, 3, 5, 7, 9]\n"
                                     "[0, 1, 2, 3, 4, 6, 7, 9]\n"
                                     "[] 0\n"
                                     "[\"a\", \"d\"]\n"
                                     "[\"d\"]\n"
                                     "[[1], [3]]\n"
                                     "[]\n"
                                     "[1.5, 2.5]\n");
    assert_codegen_out("pydel_contexts", "[0, 2, 3]\n"
                                         "[2, 3]\n"
                                         "[[1, 2], [6]]\n"
                                         "[1, 3, 4, 5, 6, 7]\n"
                                         "[3, 4, 5, 6, 7]\n"
                                         "[3, 4, 5, 6]\n"
                                         "[3, 6]\n"
                                         "lo\n"
                                         "hi\n"
                                         "step\n"
                                         "[6]\n"
                                         "[]\n");
}

/* A position that misses, an empty list and a zero step fault at the del. */
void
test_pydel_faults(void)
{
    assert_fault_position_msg_after("pydel_index_fault",
                                    "del xs[1]\n    return 0", "[1]\n",
                                    "del: the index is out of range");
    assert_fault_position_msg_after("pydel_index_empty_fault", "del xs[-1]",
                                    "0\n", "del: the index is out of range");
    assert_fault_position_msg_after("pydel_step_zero_fault", "del xs[::k]",
                                    "3\n", "slice step cannot be zero");
}

/* Literal-only str.format() and `%`: every spec family, an argument
 * evaluated once and in order, a tuple-typed operand, every block context
 * (tests/lang_cases/codegen/99_pyformat.velo). */
void
test_pyformat(void)
{
    assert_codegen_out("pyformat_brace", "42 and hi\n"
                                         "hi-42-hi\n"
                                         "   42|42   | 42  |00042\n"
                                         "3.14|   3.142|3.141590e+00|3.14159\n"
                                         "ff|FF|10|101|####ff\n"
                                         "    hi|hi    |h\n"
                                         "{} {42}\n"
                                         "a\tb\n"
                                         "hi\n"
                                         "no fields\n"
                                         "hi!\n"
                                         "10\n");
    assert_codegen_out("pyformat_percent", "42 42 42\n"
                                           "   42|42   |00042\n"
                                           "ff FF 10\n"
                                           "000000ff|ff    |\n"
                                           "2.500000 2.5    2.500 2.50    |\n"
                                           "2.500000e+00 2.5\n"
                                           "ab    ab ab   | a\n"
                                           "42 2.5 True\n"
                                           "7%\n"
                                           "ab\n"
                                           "42\n"
                                           "  2.5%\n");
    assert_codegen_out("pyformat_eval_order", "1 2 3\n"
                                              "4 5\n"
                                              "5\n"
                                              "60-70\n"
                                              "8|9\n"
                                              "9\n"
                                              "1011\n"
                                              "12\n"
                                              "12\n");
    assert_codegen_out("pyformat_tuple_operand", "7 z\n"
                                                 "    7|z  |\n"
                                                 "8 y\n"
                                                 "9 w\n"
                                                 "0 1 2 3 4 5 6 7 8 9 10 11\n");
    assert_codegen_out("pyformat_late_ok", "[1, 2] 4 6\n"
                                           "1 [1, 2] 3\n"
                                           "1 2\n"
                                           "3 2\n"
                                           "[1, 2] 3 2\n"
                                           "1 [1, 2]\n"
                                           "[1, 2] 2 False False 3\n"
                                           "[1, 2] 3\n"
                                           "[2, 4] 2\n");
    assert_codegen_out("str_of_uniform_tuple",
                       "[1, 2, 3] 9\n"
                       "[\"a\", \"b\"]!\n"
                       "[1, 2, 3] and [\"a\", \"b\"]\n");
    assert_codegen_out("str_of_mixed_tuple",
                       "[1, \"a\", 2.5, True, [3, \"b\"], #P] 33\n"
                       "[1, \"a\", 2.5, True, [3, \"b\"], #P]\n"
                       "S([7, \"z\"])\n"
                       "[1, \"q\"]\n");
    assert_codegen_out("pyformat_move_checked", "5 [3, 4] True\n"
                                                "1 2\n"
                                                "7 8\n");
    assert_codegen_out("pyformat_contexts", "box 3/3\n"
                                            "if 0\n"
                                            "else 1\n"
                                            "arm two\n"
                                            "w45\n"
                                            "in domain d\n"
                                            "g0:0\n"
                                            "g1:2\n");
}

/* Local, field and Array stores skip the write once the value faulted, a
 * checked compound op's own fault included, as the VM's store never runs. */
void
test_pymut_scalar_store_faulting_value(void)
{
    static const struct {
        const char *name;
        const char *needle;
        const char *out;
        const char *msg;
    } rows[] = {
        {"pymut_local_store_faulting_value", "x = xs[5]", "9\n",
         "index out of range"},
        {"pymut_field_store_faulting_value", ".x = xs[5]", "9\n",
         "index out of range"},
        {"pymut_local_mul_faulting_arg", "x *= xs[5]", "9\n",
         "index out of range"},
        {"pymut_field_mul_faulting_arg", ".x *= xs[5]", "9\n",
         "index out of range"},
        {"pymut_local_floordiv_zero", "x //= z", "9\n", "division by zero"},
        {"pymut_field_floordiv_zero", ".x //= z", "9\n", "division by zero"},
        {"pymut_list_floordiv_zero", "[0] //= z", "[9]\n", "division by zero"},
        {"pymut_dict_floordiv_zero", "[1] //= z", "{1: 9}\n",
         "division by zero"},
        {"pymut_array_store_faulting_value", "[0] = xs[5]", "9\n",
         "index out of range"},
        {"pymut_array_store_faulting_index", "[xs[5]] = 4", "9\n",
         "index out of range"},
        {"pymut_array_floordiv_zero", "[0] //= z", "9\n", "division by zero"},
        {"pymut_local_store_after_park", "r = await t", "9\n",
         "awaited task failed"},
        {"pymut_field_store_in_method", ".x = xs[5]", "3 9\n",
         "index out of range"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        assert_fault_position_msg_after(rows[i].name, rows[i].needle,
                                        rows[i].out, rows[i].msg);
    }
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
    RUN_TEST(test_pymeth_str_trim);
    RUN_TEST(test_pymeth_str_search);
    RUN_TEST(test_pymeth_str_affix);
    RUN_TEST(test_pymeth_str_case);
    RUN_TEST(test_pymeth_str_find_replace_n);
    RUN_TEST(test_pymeth_str_justify);
    RUN_TEST(test_pymeth_str_repeat_left);
    RUN_TEST(test_pymeth_str_split_n);
    RUN_TEST(test_pymeth_str_b_contexts);
    RUN_TEST(test_pymeth_str_contexts);
    RUN_TEST(test_pylist_inplace);
    RUN_TEST(test_pylist_pop_faults);
    RUN_TEST(test_pylist_pop_after_fault);
    RUN_TEST(test_pymut_append_faulting_arg);
    RUN_TEST(test_pymut_insert_faulting_arg);
    RUN_TEST(test_pymut_set_add_faulting_arg);
    RUN_TEST(test_pymut_setdefault_after_fault);
    RUN_TEST(test_pymut_setdefault_faulting_arg);
    RUN_TEST(test_pymut_setdefault_str_value_after_fault);
    RUN_TEST(test_pymut_shared_faulting_arg);
    RUN_TEST(test_pymut_shared_store_faulting_arg);
    RUN_TEST(test_pymut_shared_update_faulting_arg);
    RUN_TEST(test_pymut_dict_store_faulting_value);
    RUN_TEST(test_pymut_dict_store_faulting_key);
    RUN_TEST(test_pymut_list_store_faulting_value);
    RUN_TEST(test_pymut_list_store_faulting_index);
    RUN_TEST(test_pymut_list_extend_faulting_arg);
    RUN_TEST(test_pymut_list_iadd_faulting_arg);
    RUN_TEST(test_pymut_store_after_park);
    RUN_TEST(test_pymut_store_in_method);
    RUN_TEST(test_pymut_list_mul_faulting_arg);
    RUN_TEST(test_pymut_dict_mul_faulting_arg);
    RUN_TEST(test_pymut_scalar_store_faulting_value);
    RUN_TEST(test_pylist_sort_loop_flat);
    RUN_TEST(test_pylist_order_of_evaluation);
    RUN_TEST(test_pylist_operators);
    RUN_TEST(test_pylist_repeat_huge_empty);
    RUN_TEST(test_pylist_operators_order);
    RUN_TEST(test_pylist_operators_contexts);
    RUN_TEST(test_pylist_search);
    RUN_TEST(test_pylist_search_contexts);
    RUN_TEST(test_pymeth_str_char_fill);
    RUN_TEST(test_pylist_contexts);
    RUN_TEST(test_pykeyed_set);
    RUN_TEST(test_pykeyed_dict);
    RUN_TEST(test_pykeyed_faults);
    RUN_TEST(test_pykeyed_order_of_evaluation);
    RUN_TEST(test_pykeyed_contexts);
    RUN_TEST(test_pykeyed_generator_and_fault);
    RUN_TEST(test_pyitems);
    RUN_TEST(test_pyitems_contexts);
    RUN_TEST(test_pyprelude_str);
    RUN_TEST(test_pyprelude_partition_fault);
    RUN_TEST(test_pyprelude_sort);
    RUN_TEST(test_pyslice_assign);
    RUN_TEST(test_pyslice_faults);
    RUN_TEST(test_pydel_list);
    RUN_TEST(test_pydel_faults);
    RUN_TEST(test_pyformat);
#endif
    return UNITY_END();
}
