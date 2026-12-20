/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_copy.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * The builtin copies: `x.copy()` (shallow), `x.deepcopy()` and the minted
 * copy generator at the task crossings.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* gitea #808 (tests/lang_cases/codegen/34_shallow_copy.velo): `x.copy()`, the
 * builtin SHALLOW copy, lowers natively for a List, Dict (str, int and struct
 * keys), Set (int and str), struct, sum, protocol and Array, reusing the
 * container dups the task-crossing copy owns (a struct and a sum / protocol
 * take the record copy velo_cgstruct_shallow / velo_cgproto_shallow). ABSOLUTE
 * rows:
 * each prints the original after mutating the copy (independent at depth 0)
 * and an inner list / struct the copy still SHARES (copy_block_contexts:
 * a child's `q.ys.append(1)` grows `p.ys` too, so work(5) is 22, not 12). */
void
test_codegen_shallow_copy(void)
{
    assert_codegen_out(
        "copy_containers",
        "[1, 2, 3]\n[99, 2, 3, 4]\n[[1, 7], [2]]\n[[1, 7], [2], [3]]\n"
        "{\"a\": 1, \"b\": 2}\n{\"a\": 10, \"b\": 2, \"c\": 3}\n"
        "{1: 10, 2: 20}\n{1: 0, 2: 20, 3: 30}\n{1, 2}\n{1, 2, 3}\nTrue\n"
        "{\"x\", \"y\"}\n{\"y\", \"z\"}\n[]\n{\"k\": [1, 2]}\n"
        "{\"k\": [1, 2], \"j\": [0]}\n[\"a\", \"b\"]\n[\"z\", \"b\"]\n");
    assert_codegen_out("copy_structs_sums_protocols",
                       "1\n[1, 2, 3]\n5\n[1, 2, 3]\n2\n[1]\n50\n50\n1\n7\n"
                       "[1]\n[1, 2]\n77\n2\n3\n");
    assert_codegen_out("copy_array", "1.5\n0\n9\n2\n");
    assert_codegen_out("copy_async_generator_lambda",
                       "4032\n[2]\n[2, 1]\n[1, 2]\n");
    assert_codegen_value("copy_block_contexts", 329);
    assert_codegen_out("copy_sums_nested",
                       "50\n[1, 9]\n2\n[1, 9]\n1\n2\n1\n2\n3\n");
    assert_codegen_out("copy_array_view", "4\n3\n2\n");
    assert_codegen_out("copy_set_of_struct", "1\n2\nTrue\n");
    /* A struct-keyed Dict copies natively by cached hash (gitea #814): the
     * copy still finds every key, and an insert/update on it leaves the
     * original alone. */
    assert_codegen_out(
        "copy_struct_keyed_dict",
        "2\n1\n3\n10\n2\n3\nFalse\nTrue\n0\n12\n13\n50\n7\n110\n120\nFalse\n");
    assert_codegen_out("copy_tensor", "1.5\n0\n7\n2\n4\n");
    assert_codegen_out("copy_none_receiver", "True\nTrue\n1\n9\n");
    /* A stored copy of value members changes alone (gitea #1654). */
    assert_codegen_out("copy_value_members_stored",
                       "[\"A\", \"b\", \"z\"]\n[\"a\", \"b\"]\n"
                       "[[\"p\", 1], [\"q\", 3]]\n[[\"p\", 1]]\n"
                       "{\"a\": 0.5, \"b\": 2.5}\n{\"a\": 0.5}\n");
    /* Stored keys(), values() and items() of value members change alone
     * (gitea #1660). */
    assert_codegen_out("dict_views_value_members_stored",
                       "[\"A\", \"b\", \"z\"]\n[1.25, 2.5, 9.5]\n"
                       "[[\"a\", 0.5], [\"b\", 2.5], [\"q\", 3.5]]\n"
                       "{\"a\": 0.5, \"b\": 2.5}\n");
}

/* gitea #809 (tests/lang_cases/codegen/35_deep_copy.velo): `x.deepcopy()`,
 * the builtin DEEP copy, lowers natively by the task-crossing copy's own
 * mechanism (the DEEPCOPY crossing cell, E1's native half) into the task's
 * arena. ABSOLUTE rows: each mutates a member of the copy at its deepest level
 * and prints the ORIGINAL (no sharing at any depth), and two references to one
 * inner object stay ONE in the copy (a list, a struct in a list, a cycle, an
 * Array -- DEC-802-7: deepcopy_array_alias's `m2.v[0]` is 5 because `w` and
 * `v` name one block in the copy too). A Chan field is SHARED (41 arrives on
 * the original's channel), a closure field is copied by capture layout. */
void
test_codegen_deep_copy(void)
{
    assert_codegen_out(
        "deepcopy_containers",
        "[1, 2, 3]\n[99, 2, 3, 4]\n[\"a\", \"b\"]\n[\"z\", \"b\"]\n"
        "{\"a\": 1}\n{\"a\": 10, \"c\": 3}\n{1: 10}\n{1: 0}\n{1, 2}\n"
        "{1, 2, 3}\n{\"x\"}\n{\"x\", \"y\"}\n[1]\n1\n[2]\n[1, 7]\n50\n"
        "[2, 8]\n[3]\n[3, 4]\n");
    assert_codegen_out("deepcopy_structs_sums_protocols",
                       "[1]\n1\n[5]\n[5, 6]\n[1, 2]\n2\n[1]\n2\n1\n"
                       "[3, 4]\n[3]\n2\n");
    assert_codegen_out("deepcopy_cycle_and_tuple",
                       "1\n2\n30\n20\n77\n1\n[[1], 2]\n[[1, 3], 2]\n"
                       "[\"s\", [1], [2]]\n[\"s\", [1, 5], [2]]\n");
    assert_codegen_out("deepcopy_array_alias",
                       "1\n1\n0\n5\n6\n2.5\n9\n0\n4\n4\n3\n");
    assert_codegen_out("deepcopy_chan_shared", "41\n[1]\n[1, 2]\n");
    assert_codegen_out("deepcopy_closure_field", "8\n8\n[1]\n[1, 2]\n21\n");
    assert_codegen_out("deepcopy_async_generator_lambda",
                       "12\n[2]\n[2, 1]\n[1, 2]\n[1, 2, 3]\n");
    assert_codegen_value("deepcopy_block_contexts", 320);
    /* gitea #817: containers of containers / of str values / of immutable
     * tuples lower natively through the minted velo_cgdc_<token> helper
     * (codegen_copy.c): a List of Lists, a Dict of Lists, three levels, a
     * Dict of Dicts, a List of Sets, the uniform Tuple (a List at run time);
     * `ac` / `two2` / `ux` prove two references to one inner container stay
     * ONE in the copy. */
    assert_codegen_out(
        "deepcopy_nested_containers",
        "[[1], [2]]\n[[1, 7], [2]]\n[[5], [5]]\n[[5, 6], [5, 6]]\n"
        "{\"a\": [1], \"b\": [2]}\n{\"a\": [1, 9], \"b\": [2]}\n"
        "[[[1]], [[2]]]\n[[[1, 3]], [[8]]]\n{\"k\": {1: [\"x\"]}}\n"
        "{\"k\": {1: [\"x\", \"y\"], 2: [\"z\"]}}\n"
        "[{\"q\": [1]}, {\"q\": [1]}]\n[{\"q\": [1, 2]}, {\"q\": [1, 2]}]\n"
        "[{1, 2}, {3}]\n[{1, 2, 9}, {3}]\n[[1], [2]]\n[[1, 3], [2]]\n"
        "[[4], [4]]\n[[4, 5], [4, 5]]\n[]\n[[1]]\n");
    /* docs/mutability-design.md M5: the accepted twins of the interior-frozen
     * refusals (tests/lang_cases/typecheck.velo interior_ok, less its
     * lambda) print alike natively. */
    assert_codegen_out(
        "interior_frozen_twins",
        "1\n[[1, 2, 5], [1, 2, 8]] [1, 2, 5] [1, 2, 5] [1, 2, 6] [[1, 4], "
        "[2]] 1 [[1, 2]] [[0], [1], [1, 2, 9]] [[1, 2]] [1, 2] [[3, 4]] "
        "[3, 4] [[0, 1]] [1, 2]\n");
    /* docs/mutability-design.md hole 15: the accepted twins of the cross-call
     * aliasing refusals print alike natively. */
    assert_codegen_out("cross_call_alias_twins",
                       "[[4], [1, 2]]\n5 [[1, 2]] 2 [[1, 2]] {\"n\": 0} [7, 8] "
                       "[1, 2]\n");
    /* docs/mutability-design.md DEC-802-4 (b): the accepted twins of the
     * borrowing-return refusals print alike natively. */
    assert_codegen_out("borrow_return_twins",
                       "[1, 2] [3, 4, 11] [2, 4, 5] [3, 4, 11] [1, 2, 6] "
                       "[[1, 7]] [3, 9] [8, 10] [2, 0, 1, 0] [1, 2] "
                       "[3, 4, 11]\n");
    /* D10 (gitea #1338): the accepted twins of the yield refusals; the
     * generator's read after each yield sees its value unchanged, and what
     * it does not own (`enumerate`'s, a `T`) is mutated in place. */
    assert_codegen_out("yield_frozen_twins",
                       "1 [0]\n2 [1]\n1 [0]\n[101, 102] 2 1 9 5 6 [6]\n");
    assert_case_vm_int("yield_frozen_generic_struct_vm", 12);
    /* D4 (gitea #1671): a `mut self` method mutating fresh builtin results
     * over scalar members (generic and not) runs alike natively. */
    assert_codegen_out("yield_frozen_mut_below_fresh_twins",
                       "15 12 [3, 1] [2] 1 1\n1\n");
    /* D4 and D10 (gitea #1679): builtins nothing shadows stay reads in a
     * generic method and a generic generator, natively as on the VM. */
    assert_codegen_out("yield_frozen_shadow_builtins_twins",
                       "0 1 2 [1, -2]\n1 -2 2 [1, -2]\n-2 2 -2 1 -1\n"
                       "1 1 -2 1 -1\n[1, -2]\n[0, 5, 9]\n[1, 6, 9]\n"
                       "[6, 2, 9]\n[5, 2, 9]\n");
    /* A Dict of str values: each value is re-minted (the flat dict dup copies
     * the slots raw), keys of every int kind; `al2` keeps its alias. */
    assert_codegen_out(
        "deepcopy_str_valued_dicts",
        "{\"k\": \"v\", \"j\": \"w\"}\n"
        "{\"k\": \"changed\", \"j\": \"w\", \"new\": \"n\"}\n"
        "{1: \"one\", 2: \"two\"}\n{1: \"uno\", 2: \"two\", 3: \"tres\"}\n"
        "{True: \"t\", False: \"f\"}\n{True: \"yes\", False: \"f\"}\n"
        "{\"o\": {\"i\": \"x\"}}\n{\"o\": {\"i\": \"y\", \"j\": \"z\"}}\n"
        "[{\"s\": \"t\"}, {\"s\": \"t\"}]\n[{\"s\": \"u\"}, {\"s\": "
        "\"u\"}]\n0\n1\n");
    assert_codegen_out(
        "deepcopy_tuple_elements",
        "[[1, \"a\"], [2, \"b\"]]\n[[9, \"z\"], [2, \"b\"], [3, \"c\"]]\n"
        "{\"p\": [1, 1.5]}\n{\"p\": [2, 2.5], \"q\": [3, 3.5]}\n1\n2\n"
        "{1: [[1, \"x\"]]}\n{1: [[1, \"x\"], [2, \"y\"]]}\n");
    assert_codegen_out("deepcopy_nested_async_gen_lambda",
                       "1212\n[[2]]\n[[2, 1]]\n[[1, 2]]\n[[1, 2, 3]]\n"
                       "1214\n");
    assert_codegen_value("deepcopy_nested_block_contexts", 136);
    /* gitea #820 / #832: a struct leaf inside a container of containers (its
     * container-of-struct copy, the struct's __rec per element) and a tuple
     * element holding a container (the shape's `_copy__rec` + `_new`) --
     * `p` reached through two inner lists and `inner` named by two tuples
     * each stay ONE object in the copy. */
    assert_codegen_out("deepcopy_nested_struct_leaf",
                       "1 1 5 5 2\n2 3\n1 8 8\n");
    assert_codegen_out("deepcopy_nested_tuple_container",
                       "[[[1], 1], [[1], 2]]\n[[[1, 9], 1], [[1, 9], 2]]\n"
                       "{\"k\": [[3], \"s\"]}\n{\"k\": [[3, 4], \"s\"]}\n");
    /* A struct only a local container holds, one per container kind: its
     * deepcopy needs the struct's __rec worker, so it is a graph node. */
    assert_codegen_out("deepcopy_local_struct_containers",
                       "1 1 10 10 3 4\n2 3 True False\n1 7 7\n2 8 8\n");
}

/* gitea #1832: a PURE function value is a channel element. The closure is
 * copied by its capture layout into the send's region (a later append to a
 * captured list does not reach it) and outlives the task that minted it. */
void
test_codegen_chan_pure_function_value(void)
{
    assert_codegen_out("chan_pure_function_value", "16\n20\n");
}

/* gitea #832 (tests/lang_cases/codegen/39_copy_generator.velo): the ONE
 * minted copy generator at the crossings -- a spawn argument, an `await`
 * result, a channel element and a lambda capture of a container no flat
 * runtime dup copies. Each row is absolute and proves both halves: the
 * copy is private (the original prints unchanged) and an inner object
 * reached twice stays ONE in the copy (`n` is 2 in the str-dict row, `[1,
 * 9, 4]` in the nested row, `6 6` / `11` in the struct row, `2` in the
 * tuple row -- a copy that severed the alias reads 1 / `[1, 9]` / `6 5`). */
void
test_codegen_copy_generator(void)
{
    assert_codegen_out("copygen_dict_str_crossings",
                       "{1: \"one\"}\n{\"k\": \"v\", \"j\": \"w\"}\n"
                       "{\"r\": \"child\", \"j\": \"w\"}\n2 2 1\n");
    assert_codegen_out(
        "copygen_nested_crossings",
        "[[1], [2]]\n[[1], [1]]\n{\"a\": [1, 9], \"b\": [1, 9]}\n"
        "[1, 9, 4]\n2\n");
    assert_codegen_out("copygen_struct_leaf_crossings",
                       "6 6\n1 1\n11 2 2\n3 99\n");
    assert_codegen_out("copygen_tuple_slot_crossings",
                       "[[1, \"a\"], [2, \"b\"]]\n"
                       "[[1, \"a\"], [2, \"b\"], [3, \"c\"]]\n2 1\n");
    assert_codegen_out("copygen_capture_crossings", "16027\n4 4\n");
    /* A request channel's REPLY of a minted shape and of a List of structs
     * (the reply type, `Chan[Req, Resp]`'s key, latches the helpers too). */
    assert_codegen_out("copygen_reply_crossings",
                       "{\"k\": \"v\"}\n[[7, 8], [7, 8]]\n13 13\n3\n");
    /* A sync call to a parking task / method (the hidden spawn, E2) with
     * a Dict[str, str], a Dict[str, List[int]] and a List[List[int]]. */
    assert_codegen_out("copygen_sync_call_to_async",
                       "7 10 103\n{\"a\": \"xyz\"} [1]\n");
    assert_codegen_value("copygen_block_contexts", 3436);
    /* A multi generic copyable only per instantiation (Only[int] is, a
     * sibling instantiation is not): the enclosing Outer[int]'s copy
     * names Only[int]'s __rec, so that instantiation's copy is emitted
     * (gitea #840); `22` is the alias kept. */
    assert_codegen_out("copygen_generic_field_inst", "22 [7] [7] 4\n");
    /* A struct FIELD holding a nested container (List[List[int]],
     * Dict[str, List[int]], a generic's List[List[T]]): the struct's worker
     * copies it through the generator's helper on its own map -- `33` (one
     * inner list reached through both fields), `22` (a result's and a
     * received copy's), `2` (a .deepcopy()); a map per field reads 22. */
    assert_codegen_out("copygen_struct_field_nested",
                       "33 22 2 [[1], [1]] {\"k\": [1], \"j\": [1]}\n");
    /* A struct in a tuple slot of a minted shape (List[Tuple[int, Q]], a
     * Dict of nested tuples of Q): copied through Q's `__rec` on the shape's
     * map -- `9 7 5`, one Q reached twice stays one (a flat copy reads 1). */
    assert_codegen_out("copygen_tuple_struct_slot", "9 7 1 5 1\n");
    /* A struct field holding a nested container of structs (List[List[S]],
     * Dict[str, List[S]], a generic's List[List[E]], a struct reaching itself
     * through List[List[T]]): one S reached through both fields and both
     * rows stays one -- `992`, `86` and `7` (a map per field reads less). */
    assert_codegen_out("copygen_struct_field_nested_structs",
                       "992 9 86 1 7 1 9\n");
    /* The same shape whose copy helper cannot be named (a long struct
     * name): the gate declines rather than the emitter falling back to a
     * flat dup that shares the inner lists. */
    assert_codegen_declines("copygen_struct_field_nested_long_name_declines",
                            91);
    /* The same shape under the buffered-name cap lowers natively. */
    assert_codegen_value("copygen_struct_field_nested_long_name_lowers", 91);
    /* Sum slots inside a minted shape (List[List[Shape]], Dict[str,
     * List[Shape]]) at a `.deepcopy()` and a spawn: each cell re-minted
     * around its variant's copy on the shape's map -- one Circle reached
     * through two rows and two cells stays one (`2` after one append; a
     * per-cell copy reads 1), the original's stays 1. */
    assert_codegen_out("copygen_sum_slots", "2 2 1\n223 1 2 2 1\n");
    /* Function-value and Array slots: the copy's record keeps its own
     * captured list (`11`, the original's reads 12), and one Array reached
     * through two rows stays one block (`7`, the original's `3`). */
    assert_codegen_out("copygen_fn_array_slots", "1112 73\n");
    /* The same slots inside a struct FIELD's minted shape, on the struct
     * worker's map: one Circle reached through `rows` and `named` stays one
     * (`2217`, `2 2`: a map per field reads 1), the original's stays 1. */
    assert_codegen_out("copygen_struct_field_byref_slots",
                       "2217 1 3 2 2 2 2\n");
    /* A generic struct's nested field reaches its sum only under the
     * instantiation's bind, so the proto-copy latch must ask under it (else
     * the minted helper names an undefined velo_cgproto_copy__rec). */
    assert_codegen_out("copygen_generic_field_sum_slot", "2 2 1\n22 1\n");
    /* A tuple FIELD (and a List of tuples) holding a struct, a sum, a generic
     * struct or a function value: each position through the shape's
     * `_copy__rec` on the struct worker's map, so one object reached through
     * the tuple and another field stays one -- `9`, `22` (a circle grown
     * through one slot and read through the other), `93`, `23`; a map per
     * field reads 1, 21, 13, 22. */
    assert_codegen_out("copygen_tuple_field_struct", "9 7 k 1 5 1\n");
    assert_codegen_out("copygen_tuple_field_sum", "22 3 3 1 2 2 1\n");
    assert_codegen_out("copygen_tuple_field_generic", "93 5 1 6\n");
    assert_codegen_out("copygen_tuple_field_function", "23 2 1\n");
    /* A tuple with a function position in a List, a Dict, a result and a
     * yield: the slot names it through the buffered namer. */
    assert_codegen_out("copygen_tuple_func_slots", "14 8 6\n");
    /* A generic element struct at every container level: per instantiation
     * through G[int]'s own `__rec`, one G reached twice stays one -- `94`,
     * `8`, `7`, `6`; the tree `10` reaches its own generic. */
    assert_codegen_out("copygen_generic_elem_nested", "94 8 2 10 7 1 6\n");
    /* Channels and a capture of the same shapes, and a tuple slot closing a
     * type-level cycle through a sum and a List[Tuple]. */
    assert_codegen_out("copygen_tuple_slot_chan_capture",
                       "8\n3 4\n2 2\n25 1\n");
    assert_codegen_out("copygen_tuple_slot_cycles", "6 15 4 2\n");
    /* One instantiation copies, its sibling cannot: only the copyable one's
     * copy exists, and a tuple position names it alone. A sum position with
     * no copy stays in-task, its crossing declines. */
    assert_codegen_out("copygen_tuple_slot_inst_mix", "2 1 1\n");
    assert_codegen_declines("copygen_tuple_sum_no_copy_declines", 0);
    /* Graph-ness read off the tuple or the shape alone: no other field or
     * signature names the struct, so a flat copy splits the alias (`1 1`,
     * `1 1`). */
    assert_codegen_out("copygen_tuple_fields_only", "9 1\n");
    assert_codegen_out("copygen_generic_elem_bare", "8 1\n");
    assert_codegen_out("copygen_tuple_sum_print", "[1, #Circle]\n");
    assert_codegen_out("copygen_tuple_deep_sum_capture", "8 3\n");
    assert_codegen_out("copygen_tuple_deep_sum_slot", "39 3\n");
    assert_codegen_out("copygen_tuple_deep_dict_merge", "3 24\n");
    assert_codegen_out("copygen_tuple_handle_struct_slot", "19 2\n");
    assert_codegen_out("copygen_tuple_list_literal_read", "3\n");
    assert_codegen_out("copygen_struct_fault_value_first_sum", "2\n");
    assert_codegen_out("copygen_struct_fault_value_first_range", "2\n");
    /* A generic argument that mentions the enclosing generic's own T, of the
     * same name: binding it unresolved made T its own definition and the
     * emitter recursed forever. */
    assert_codegen_out("copygen_generic_name_capture", "1\n");
    assert_codegen_out("copygen_generic_name_capture_self", "1\n");
    assert_codegen_out("copygen_generic_compound_arg", "1\n");
    /* G[List[C]]: the field is a container of structs only under the bind,
     * so C's `<pfx><S>__rec` must be emitted for it. */
    assert_codegen_out("copygen_generic_container_of_struct", "1\n");
    assert_codegen_out("copygen_generic_container_of_struct_tuple", "1\n");
    assert_codegen_out("copygen_generic_container_self", "1\n");
    /* `Tuple[G[T], int]` and `Tuple[G[int], int]` name one typedef. */
    assert_codegen_out("copygen_tuple_generic_open_shape_dedup", "2\n");
    /* A hoisted ctor argument takes its temp's type from the field under
     * the instantiation (`List[Tuple[S, T]]` has none unbound). */
    assert_codegen_out("copygen_ctor_hoisted_open_field", "2 1\n");
    assert_codegen_out("copygen_tuple_nested_two_insts", "3 c\n");
    /* A nominal argument over the same parameter name binds safely. */
    assert_codegen_out("copygen_generic_nominal_nesting", "3 1\n");
    /* An argument holding `G[T]` inside a tuple: the mangling walks it, so
     * it must never bind T to itself (an emitter stack overflow). */
    assert_codegen_out("copygen_generic_tuple_arg_over_generic", "2\n");
    /* A generic's tuple field, a shape per instantiation; at T = its other
     * position the value is a uniform tuple the field cannot hold. */
    assert_codegen_out("copygen_tuple_field_two_insts", "1 1 2\n");
    assert_codegen_declines("copygen_tuple_field_turns_uniform_declines", 0);
    assert_codegen_declines("copygen_tuple_field_turns_uniform_str_declines",
                            0);
    /* Type arguments are substituted at every depth before a bind: L[L[T]]
     * with `v: List[T]`, another parameter name, a shape's container and
     * deep nominal positions, compound arguments. */
    assert_codegen_out("copygen_generic_nested_compound_fields", "3 1 y\n");
    assert_codegen_out("copygen_generic_nested_other_param_name", "1\n");
    assert_codegen_out("copygen_tuple_container_positions_two_insts",
                       "2 3 t v 5 w\n");
    assert_codegen_out("copygen_generic_compound_args_substitute", "8 4\n");
    assert_codegen_declines("copygen_generic_compound_arg_uniform_declines", 0);
    assert_codegen_value("copygen_tuple_mixed_insts_lowers", 3);
    assert_codegen_declines("copygen_generic_unminted_inst_declines", 1);
    assert_codegen_out("copygen_generic_one_c_name_two_types", "4\n");
    /* The mangled name erases a container's element, so a sibling that
     * shares it has no copy of its own: asked by shape, not by name. */
    assert_codegen_declines("copygen_inst_erased_element_declines", 19);
    assert_codegen_declines("copygen_inst_erased_generic_element_declines", 4);
    /* The same question at each crossing that names the generic directly. */
    assert_codegen_declines("copygen_inst_deepcopy_entry_declines", 11);
    assert_codegen_declines("copygen_inst_capture_entry_declines", 51);
    assert_codegen_declines("copygen_inst_spawn_arg_entry_declines", 51);
    assert_codegen_declines("copygen_inst_result_entry_declines", 51);
    assert_codegen_declines("copygen_tuple_uniform_outer_turns_declines", 1);
    /* Many instantiations reaching each other lower and copy; the system
     * rows copy_gate_*_is_linear hold the gate's clock. */
    assert_codegen_out("copygen_gate_complete_insts", "1 0\n");
    assert_codegen_out("copygen_gate_mutual_insts", "1\n");
    /* A mixed tuple is heterogeneous (gitea #895), so it is no List and no
     * sibling shares its C name: each lowers. */
    assert_codegen_value("copygen_mixed_tuple_rep_field_lowers", 3);
    assert_codegen_value("copygen_mixed_tuple_rep_uniform_lowers", 4);
    assert_codegen_value("copygen_mixed_tuple_rep_spawn_lowers", 6);
    /* Another instantiation of a struct on the path is not a cycle. */
    assert_codegen_declines("copygen_polyrec_deepcopy_declines", 1);
    assert_codegen_declines("copygen_polyrec_spawn_declines", 1);
    assert_codegen_declines("copygen_polyrec_chan_declines", 1);
    /* G[T] under an enclosing generic's bind, two instantiations. */
    assert_codegen_out("copygen_generic_under_bind", "7 xyz\n");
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
    RUN_TEST(test_codegen_shallow_copy);
    RUN_TEST(test_codegen_deep_copy);
    RUN_TEST(test_codegen_chan_pure_function_value);
    RUN_TEST(test_codegen_copy_generator);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
