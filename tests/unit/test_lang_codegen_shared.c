/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_shared.c
 * @brief `shared Dict` / `shared Set` on both backends (gitea #68 S1-S3:
 *        tests/lang_cases/codegen/53_shared.velo, 54_shared_str.velo,
 *        55_shared_str_values.velo, 56_shared_txn.velo; #1064 L3a:
 *        64_shared_bulk.velo; L3c: 65_shared_snapshot.velo; #1083:
 *        67_scoped_pools_shared.velo; S5: 68_shared_list.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. A missing key faults "key not found" on both; a fault stores
 * nothing. One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h" /* VELO_OP_SHARED_COPY */
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h" /* velo_lang_compile_program */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every single operation (§2.2) on int, float, bool and enum keys and values:
 * the read, get, in, len, the store, del, every augmented assignment, the
 * handle copied to a second binding, the `shared Dict[K, V](d)` copy, and the
 * set's add and remove. */
void
test_shared_single_ops(void)
{
    assert_codegen_out("shared_single_ops",
                       "15 -1 20\nTrue False 3\n2 False 70\n8\n50 3\n4 0.5\n"
                       "1.5 5 2\nFalse True False\n3 False\n2 True False\n"
                       "1 False\nTrue False\n");
}

/* The sync block contexts: if/elif/else, a nested if, while, for, a match
 * arm, a defer body, a struct method, a sync callee's parameter and its
 * returned handle. */
void
test_shared_block_contexts(void)
{
    assert_codegen_out("shared_block_contexts",
                       "42\n3 3 False True False\n70\nFalse\n80\n6\n90\n95\n"
                       "1.5 False\nFalse True\n");
}

/* The parking contexts: a parking task, a generator, park-bearing
 * if/match/while, a coop loop, a Domain body, a select arm, and spawned
 * children that write the parent's collection (the SHARE crossing: the
 * parent reads what eight children wrote); and a `with <file>` body. */
void
test_shared_parking_contexts(void)
{
    assert_codegen_out("shared_parking_contexts",
                       "102\n2\n1\n2\n6\n10 1\n9 12 34\n61\n");
    assert_codegen_out("shared_with_file", "12\n");
}

/* A struct field holding a handle: a spawned child's copy of the struct and
 * `.deepcopy()` share the one collection (the SHARED row's member cells). */
void
test_shared_struct_member(void)
{
    assert_codegen_out("shared_struct_member", "3 12 5\n9\n");
}

/* A missing key faults with Dict's "key not found" (a read, a del, a `+=`
 * after a park), a Set's remove() of a missing element with Set's wording,
 * and `//= 0` with the division fault. */
void
test_shared_faults(void)
{
    assert_fault_position_msg_after("shared_missing_key", "print(d[9])", "1\n",
                                    "key not found");
    assert_fault_position_msg_after("shared_del_missing", "del d[9]", "1\n",
                                    "key not found");
    assert_fault_position_msg_after("shared_set_remove_missing", ".remove(9)",
                                    "1\n",
                                    "remove(): the element is not in the set");
    assert_fault_position_msg_after("shared_aug_missing_parked", "[9] += 1",
                                    "parked\n", "key not found");
    assert_fault_position_msg_after("shared_aug_div_zero", "[1] //= 0", "1\n",
                                    "division by zero");
}

/* A build that never yields (gitea #1049): its writer reports its own
 * quiescence after a commit and frees its limbo inside the loop, so the
 * build's RSS growth stays under twice a yielding build's, both dicts alive
 * so neither reuses the other's memory; without it every displaced node
 * waits in the limbo (about ten times as much). RSS is read from /proc
 * (an unreadable one prints False first), a ratio on one run, so load does
 * not move it. */
void
test_shared_nonyield_memory(void)
{
#if !defined(__linux__)
    TEST_IGNORE_MESSAGE("the case reads its resident set from /proc");
#endif
    assert_codegen_out("shared_nonyield_memory", "100000 100000\nTrue True\n");
}

/* Every single operation on str and bytes keys (S2): keys built by concat,
 * slicing and f-strings in distinct storage find each other, keys minted in
 * a loop body outlive its rewind (the collection holds its own copy), the
 * empty key, a long key, `shared Dict[K, V](d)` from a str-keyed Dict. */
void
test_shared_str_single_ops(void)
{
    assert_codegen_out("shared_str_single_ops",
                       "5 -1 5 True False 1\n2 False 9 7 True\n0 20 5\n"
                       "15 6\n1\n50 7\n2 True True False\n1 False\n"
                       "True False\n1.5 5 2\nTrue False\n");
}

/* str keys in every sync block context (as test_shared_block_contexts). */
void
test_shared_str_block_contexts(void)
{
    assert_codegen_out("shared_str_block_contexts",
                       "42\n3 4 False True False\n70\nFalse\n80\n7\n40\n"
                       "45\n1.5 False\n");
}

/* str keys in every parking context, spawned children writing keys they
 * minted themselves (the SHARE crossing), and a `with <file>` body. */
void
test_shared_str_parking_contexts(void)
{
    assert_codegen_out("shared_str_parking_contexts",
                       "102\n2\n1\n2\n6\n10 1 5\n9 12 34\n61\n");
    assert_codegen_out("shared_str_with_file", "12\n");
}

/* A missing str or bytes key faults as an int key does. */
void
test_shared_str_faults(void)
{
    assert_fault_position_msg_after("shared_str_missing_key",
                                    "print(d[\"zz\"])", "1\n", "key not found");
    assert_fault_position_msg_after("shared_str_del_missing", "del d[b\"zz\"]",
                                    "1\n", "key not found");
    assert_fault_position_msg_after("shared_str_set_remove_missing",
                                    ".remove(\"zz\")", "1\n",
                                    "remove(): the element is not in the set");
    assert_fault_position_msg_after("shared_str_aug_missing", "[\"zz\"] += 1",
                                    "1\n", "key not found");
}

/* str and bytes VALUES: every op; a read is a copy that outlives a later
 * replace or del; values minted in a loop body; `shared Dict[K, V](d)`. */
void
test_shared_strval_single_ops(void)
{
    assert_codegen_out("shared_strval_single_ops",
                       "xy z dflt z 1\nv0 v2v2v2 4\nv1v1 False 3\n0 True\n"
                       "400 True\nvia e\nb\"hi\" b\"\" b\"no\" 2\nq s 2\n"
                       "one\n");
}

/* str values in every sync block context. */
void
test_shared_strval_block_contexts(void)
{
    assert_codegen_out("shared_strval_block_contexts",
                       "two!\n3 1 gone\nseven\nFalse\ndeferred\nfff\nn4\n"
                       "b\"gee\" False\n");
}

/* str values across parks (a value read before a park survives a replace
 * made during it), a generator, spawned children, a select arm and a coop
 * loop; and a missing key's fault. */
void
test_shared_strval_parking_contexts(void)
{
    assert_codegen_out("shared_strval_parking_contexts",
                       "before after 2\ng0\ng1\nc5\n9 c17\nc30+\n2\n");
    assert_fault_position_msg_after("shared_strval_missing_key", "print(d[9])",
                                    "1\n", "key not found");
}

/* The transaction block (S3, §4): its operations, every block context
 * (§4.4), and every aborting exit -- `fail`, `!`, a fault in a body, in a
 * generator's and in a dunder's -- after which the thread commits again. A
 * fault's abort runs before a defer armed outside the block, so the defer's
 * single op publishes (fault_then_defer's 64, pull_then_defer's 66, eager's
 * 68: a generator pulled lazily and one collected eagerly). A block in a
 * `parallel for` body (shared_txn_pfor) commits whole under placement, and
 * one capturing a Chan beside the handle sends and receives on it
 * (pfor_captures_chan_and_shared). */
void
test_shared_txn(void)
{
    assert_codegen_out("shared_txn_ops", "15 35 True -1 False 3 1\n"
                                         "False 15\nv vw vw! True\n"
                                         "False True 1\n");
    assert_codegen_out("shared_txn_contexts",
                       "0 1 2 1 1 40\nTrue False 70 30\n<15,0>\n1\n2\n5\n"
                       "5 7\n2 1\n8\n");
    assert_codegen_out("shared_txn_pfor", "32 68 64 100 31\n3 2 True 7\n");
    assert_codegen_out("pfor_captures_chan_and_shared", "8 49 28 84\n");
    assert_codegen_out("shared_txn_aborts",
                       "failed boom 1\nfailed zero 0\n"
                       "False False False False\n"
                       "False True False True True\n7 8 5\n");
    /* A block inside a defer body that faults is aborted: on a generator's
     * close and a cancel (the landing's fault ends the chain), and by its
     * own landing on a normal exit, a task's fault chain and a generator's
     * (exhaustion, pulled and eager, and its fault chain): the thread
     * commits a block afterwards, and nothing the aborted blocks wrote is
     * published (gitea #1060). */
    assert_codegen_out("shared_txn_in_defer",
                       "close defer\ncancel defer\n"
                       "exit defer\nfault defer\nfirst armed False\n"
                       "exh defer\nexh defer\ngen fault defer\n"
                       "gen first armed False\nconsumer defer False\n"
                       "False False False False False False 9 1\n");
}

/* The `shared` qualifier (DEC-68-24): `{}` and the explicit `shared T()` /
 * `shared Dict[K, V](d)` in a method, a generator, a loop, a match arm, a
 * defer, a Domain body and a lambda; `shared` as a task, a field, a
 * parameter and a local; and one generic instantiated at `Dict[int, int]`
 * and at `shared Dict[int, int]`, and at two shared Dicts that differ only
 * in the key (a clone each, not one); `{}` / `set()` reaching a shared slot
 * by assignment, argument and constructor. A handle reached past a Domain
 * join only through a generator, a parameter, a loop's iterable or a
 * deferred body keeps the task's pool. A List, Dict or tuple of Chan
 * handles lowers as one of shared handles does. */
void
test_shared_qualifier(void)
{
    assert_codegen_out("shared_qualifier_forms", "deferred 0\n22 0 2\n");
    assert_codegen_out("shared_contextual_names", "3 True True\n");
    assert_codegen_out("shared_generic_instances", "5 7 2 30 True\n40\n");
    assert_codegen_out("shared_generic_keys", "10 20 True True\n");
    assert_codegen_out("shared_brace_slots", "0 0 0 True\n");
    assert_codegen_out("shared_handle_list",
                       "4 2 1 1 30 40\n3 55 0\n8\n1 1\n3\n");
    assert_codegen_out("shared_handle_containers",
                       "2 2 3 7 7 8 3\n9 5 2\n4 4 3\n");
    assert_codegen_value("shared_handle_list_result", 7);
    assert_codegen_value("shared_handle_tuple_result", 7);
    assert_codegen_out("shared_handle_kept_past_join", "14 6 42\n");
    assert_codegen_out("shared_handle_kept_past_join_loops", "1\n3 1 3\n");
    assert_codegen_out("chan_handle_containers",
                       "3 1 3 7 7 8 3 7 1\n9 10 2 1\n11 12 13 7\n3 6\n");
    assert_codegen_out("chan_handle_kept_past_join", "12 5 42\n");
    assert_codegen_value("chan_handle_list_result", 7);
    assert_codegen_out("parking_handle_results", "3 9 5 6 0 14 7 7\n5 5 1\n");
    assert_codegen_out("parking_handle_result_chains", "3 21 1 1\n");
    /* Its deadline run is codegen_parity_asan's (borrow_giveup_). */
    assert_codegen_loaded_pure_value("borrow_giveup_chan_result", 1);
}

/* A shared List's transaction block (DEC-68-31): appends are deferred to the
 * commit, where a block's appends land side by side at the end of the root
 * it publishes on; keyed reads and writes are validated, so concurrent
 * blocks lose no increment; an index past the snapshot's end faults and
 * commits nothing, and a computed negative index faults (it would read the
 * length). */
void
test_shared_list_txn(void)
{
    assert_codegen_out("shared_list_txn_ops",
                       "3 15 20 15\na! bc 2\n401 200 True\n");
    assert_fault_position_msg_after("shared_list_txn_range", "got = xs[1]",
                                    "1\n", "index out of range");
    assert_fault_position_msg_after(
        "shared_list_txn_negative", "[i] = 2", "1\n",
        "a negative index on a shared List inside its transaction block (it "
        "reads the length); index from the start");
}

/* `shared List[T]` (S5): every op on every element kind (`extend` too, a run
 * that lands whole; `xs[i] op= v`, one atomic update; the copy-in `shared
 * List[T](xs)`; copy(), iteration, `in` and slicing, each one snapshot),
 * every block context, spawned appenders (no element lost), a struct member,
 * a `parallel for` capture, and List's own fault for each miss -- the same
 * text and position as the plain List twin's, on both backends. */
void
test_shared_list(void)
{
    assert_codegen_out("shared_list_ops",
                       "0\n3 1 3 3 1\n-10 20 30\n30 2 20\n3 -5\n"
                       "0.25 2.5 2.5 1\nFalse False\nTrue True True\n"
                       "q\ngamma beta! 1 5\n2\n");
    assert_codegen_out("shared_list_block_contexts",
                       "20\n3\n99 4\n7 2\n9 14\nmade more 2\n");
    assert_codegen_out("shared_list_parking_contexts", "50\n1\n3\n5\n39 204\n");
    assert_codegen_out("shared_list_struct_member",
                       "5 first\nchanged True 4\n");
    assert_codegen_out("shared_list_pfor_capture", "24 84 14\n");
    assert_codegen_out("shared_list_select_and_with_file", "3\n7 5\n");
    (void)remove("velo_cg_shared_list_with.tmp"); /* the case writes it */
    assert_codegen_out("shared_list_str_pops", "3890 0\n");
    assert_codegen_out("shared_list_temporary", "0\n");
    assert_codegen_out("shared_list_aug",
                       "27 3 64 7\n0.265625\n65\n130 54 1065 107\n"
                       "135 110 110\n1065\n1066\n1068\n103\n1135 102\n"
                       "1246\n1076 7\n600 152 160\n");
    (void)remove("velo_cg_shared_list_aug.tmp"); /* the case writes it */
    assert_codegen_out("shared_list_copy_in",
                       "3 30 2 3 4\nbc 2\n1 2.5 True False True\n0\n5 7 9\n"
                       "4 9\n1\n2\n3\n2\n5 10\n");
    assert_codegen_out("shared_list_snapshot_reads",
                       "4 8 5\n35 True False True\n[6, 7] [5, 7, 9] [8, 9] []\n"
                       "[25, 49, 81]\na!\nbc!\nTrue [\"a\"] [\"a\", \"bc\"]\n"
                       "[1.5, 2] True True\n5\n[5, 6]\nTrue\n5\n[9]\n"
                       "True False\n5035\n5\n6\n7\n8\n9\n10 900\n10 1700\n"
                       "10 13\n");
    /* gitea #1220: `v in xs` searches one snapshot in place, every element
     * kind, the needle evaluated once. */
    assert_codegen_out("shared_list_in_search",
                       "True False True True [5]\nTrue True False False\n"
                       "True False False True\nTrue False\nFalse\n");
    /* gitea #1220: `xs[a:b]` reads just the window of one snapshot. */
    assert_codegen_out(
        "shared_list_slice_window",
        "[6, 9, 12] [0, 3, 6] [201, 204, 207] [201, 204, 207] [0, 3, 6] [204]\n"
        "[] [] [] [0, 3] [0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, "
        "42, 45, 48, 51, 54, 57, 60, 63, 66, 69, 72, 75, 78, 81, 84, 87, 90, "
        "93, 96, 99, 102, 105, 108, 111, 114, 117, 120, 123, 126, 129, 132, "
        "135, 138, 141, 144, 147, 150, 153, 156, 159, 162, 165, 168, 171, 174, "
        "177, 180, 183, 186, 189, 192, 195, 198, 201, 204, 207] 70\n"
        "[93, 96, 99] [189, 192, 195]\n"
        "[3, 6, 9] [1, 4]\n"
        "[\"bb\", \"ccc\"] [\"d\"] [\"a\"] []\n"
        "[1.5, 2.5] [0.5, 1.5]\n"
        "[] [] []\n"
        "3 4\n"
        "[0, 6, 12]\n");
    /* A bound or needle that writes the List: a written copy() snapshots
     * first; the checker's own wrapper reads once the operands are done. */
    assert_codegen_out("shared_list_read_order",
                       "[1, 2, 3] [1, 2, 3, 99, 99]\nTrue False\nFalse\n");
    assert_codegen_out("shared_list_extend",
                       "8 1 3 5 20\n16\n18 301 200\n20 41\n23 52\n25\n27\n"
                       "29 1001 60 61\n2.5 True False True bc 2 t1 6\n"
                       "60 True\n");
    static const struct {
        const char *name;
        const char *needle;
        const char *before;
        const char *msg;
    } faults[] = {
        {"shared_list_index_range", "print(xs[2])", "1\n",
         "index out of range"},
        {"plain_list_index_range", "print(xs[2])", "1\n", "index out of range"},
        {"shared_list_negative_range", "print(xs[-2])", "1\n",
         "index out of range"},
        {"shared_list_set_range", "[1] = 5", "1\n", "list index out of range"},
        {"plain_list_set_range", "[1] = 5", "1\n", "list index out of range"},
        {"shared_list_pop_empty", "print(xs.pop())\n    print(\"not", "a\n",
         "pop(): the list is empty"},
        {"plain_list_pop_empty", "print(xs.pop())\n    print(\"not", "a\n",
         "pop(): the list is empty"},
        {"shared_list_extend_fault", ".extend([10 // d", "1\n",
         "division by zero"},
        {"shared_list_aug_range", "[3] += 1", "6\n", "index out of range"},
        {"plain_list_aug_range", "[3] += 1", "6\n", "index out of range"},
        {"shared_list_aug_div_zero", "[0] //= 0", "7\n", "division by zero"},
    };
    for (size_t i = 0; i < sizeof faults / sizeof faults[0]; i++) {
        assert_fault_position_msg_after(faults[i].name, faults[i].needle,
                                        faults[i].before, faults[i].msg);
    }
}

/* The bulk ops on a shared receiver with a plain source (gitea #1064 L3a,
 * 64_shared_bulk.velo): every form, key and value kind and source shape, one
 * commit each; every block context and a transaction block's buffered
 * forms; a faulting source faults before the op. */
void
test_shared_bulk(void)
{
    assert_codegen_out("shared_bulk_ops",
                       "6 True True\n5 False\n3 False True False\n3\n0\n"
                       "3 False True\n2 True False\n1 True False\n1 True\n"
                       "100 20 30 3\none deux trois 3\n3.75\n10 22 33 3\n"
                       "v2 u 2\nTrue False 2\n");
    assert_codegen_out("shared_bulk_contexts",
                       "2 True False\n2\nFalse\nTrue\n7\n5 16\n8\n9\n"
                       "10\nFalse True True\nTrue\n"
                       "True False False True 16\n-1 81 6\n");
    assert_codegen_out("shared_bulk_comprehension_source",
                       "8 True True True 7 1 -6\n");
    assert_codegen_out("setdefault_shared", "2 1 2\n2 2 2\nx x x\n9 7 2 3\n"
                                            "8 4 5\n");
    assert_fault_position_msg_after("shared_bulk_fault", "s |= {xs[5]}", "1\n",
                                    "index out of range");
}

/* The forms that read a whole shared operand from one snapshot (gitea #1064
 * L3c, #1088, 65_shared_snapshot.velo): `copy()`, the non-mutating operators
 * and methods and the subset tests with a shared operand on either side
 * (empty operands, `s | s`), a shared source into a shared or plain receiver
 * (str keys under two seeds, `d.update(d)`), every block context; a faulting
 * operand faults before the snapshot. */
void
test_shared_snapshot(void)
{
    assert_codegen_out(
        "shared_snapshot_ops",
        "{1, 3, 5, 9} 3 False\n"
        "set() {1, 3, 5} set() set() {1, 3, 5}\n"
        "{1, 3, 5, 7} {7, 3, 1, 5} {3} {5}\n"
        "{3, 5} {2} {3, 5, 8} {8, 1, 3}\n"
        "{1, 3, 5} set() {1, 3, 5} set()\n"
        "{1, 3, 5, 0} {3} {1, 3}\n"
        "{3, 5, 8} {2, 1, 3, 5}\n"
        "True True True\n"
        "True False True\n"
        "True True False True\n"
        "3 True 1 True True False\n"
        "{Color.RED, Color.BLUE} True\n"
        "{-1: \"minus\", 2: \"two\"} {-1: \"minus\", 2: \"deux\", 3: "
        "\"trois\"} {3: \"x\", 2: \"two\", -1: \"minus\"}\n"
        "10 20 2 1\n"
        "{1: 1.5} {1: 1.5}\n"
        "True 1\n"
        "{} {}\n");
    assert_codegen_out("shared_snapshot_sources", "{1, 2, 3, 4}\n"
                                                  "{1, 2}\n"
                                                  "{1}\n"
                                                  "{1}\n"
                                                  "set()\n"
                                                  "{0, 1, 4, 3, 9}\n"
                                                  "{0}\n"
                                                  "{1, 3, 4, 9}\n"
                                                  "set()\n"
                                                  "2 True False\n"
                                                  "1 True\n"
                                                  "10 20 2\n"
                                                  "2 10\n"
                                                  "10 20 3 3\n"
                                                  "0\n");
    assert_codegen_out("shared_snapshot_contexts", "{1, 2, 20}\n"
                                                   "True\n"
                                                   "True\n"
                                                   "{2}\n"
                                                   "{1, 2}\n"
                                                   "{2}\n"
                                                   "{1, 2, 3}\n"
                                                   "{1, 2, 3, 7}\n"
                                                   "2\n"
                                                   "30\n"
                                                   "4\n"
                                                   "4\n"
                                                   "4 True\n"
                                                   "3 {1, 2, 3}\n"
                                                   "{2, 3}\n");
    assert_codegen_out("shared_snapshot_with_file", "2\n");
    assert_codegen_out("shared_snapshot_literal_operand",
                       "{1, 2} {1, 2} set() {1, 2} {1, 2}\n"
                       "{\"a\": 0.5} {\"a\": 0.5, \"b\": 1.5} 1\n");
    assert_fault_position_msg_after("shared_snapshot_fault",
                                    "print(s | {xs[5]})", "1\n",
                                    "index out of range");
}

/* How many times @p needle occurs in @p hay. */
static size_t
occurrences(const char *hay, const char *needle)
{
    size_t n = 0;
    for (const char *p = strstr(hay, needle); p != NULL;
         p = strstr(p + 1, needle)) {
        n++;
    }
    return n;
}

/* The case @p name compiled for the VM: its SHARED_COPY instructions. */
static size_t
vm_shared_copies(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &compiled, &diag),
        diag.msg);
    size_t n = 0;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_chunk_t *c = &compiled.functions[f].chunk;
        for (size_t i = 0; i < c->count; i++) {
            n += c->code[i].op == VELO_OP_SHARED_COPY;
        }
    }
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return n;
}

/* One collection on both sides of a whole-operand read (`s - s`,
 * `s.issubset(s)`, `d | d`, `h.s - h.s`) is copied from ONE snapshot, so a
 * concurrent commit cannot make `s - s` non-empty; a different collection
 * (`s - t`) keeps its own. No output can show a race this rare, so the copies
 * themselves are counted: 5 shared pairs and one mixed pair, 7 copies, on
 * both backends. */
void
test_shared_snapshot_same_operand(void)
{
    assert_codegen_out("shared_snapshot_same_operand",
                       "set() set() True {1: 10}\n"
                       "set() {1, 3}\n");
    TEST_ASSERT_EQUAL_size_t(7,
                             vm_shared_copies("shared_snapshot_same_operand"));
    char *src = velo_case("codegen", "shared_snapshot_same_operand");
    TEST_ASSERT_NOT_NULL(src);
    char *c = emit_program_text(src);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_size_t(7,
                             occurrences(c, "velo_cgshared_copy_set(") +
                                 occurrences(c, "velo_cgshared_copy_dict_ii("));
    free(c);
    free(src);
}

/* A loop pass storing fresh keys and values into shared collections, every
 * copying operation included, rewinds (gitea #1083,
 * 67_scoped_pools_shared.velo; also run under codegen_parity_asan): each copy
 * outlives the pass, and the values read back at the end are the copies. */
void
test_shared_stores_in_rewinding_pass(void)
{
    assert_codegen_out("scope_rewind_shared_stores",
                       "50 66 522077 38406 value-2957\n");
    /* A read is a copy minted in the pass: used inside it the loop rewinds;
     * bound to an outer name it declines (the VM read freed memory). */
    assert_codegen_out("scope_rewind_shared_read_pass_local",
                       "10290 value-number-391-aaaa alpha\n");
    assert_codegen_out("scope_rewind_carried_shared_read_outer",
                       "value-number-4-aaaa alpha\n");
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
    RUN_TEST(test_shared_single_ops);
    RUN_TEST(test_shared_block_contexts);
    RUN_TEST(test_shared_parking_contexts);
    RUN_TEST(test_shared_struct_member);
    RUN_TEST(test_shared_faults);
    RUN_TEST(test_shared_nonyield_memory);
    RUN_TEST(test_shared_str_single_ops);
    RUN_TEST(test_shared_str_block_contexts);
    RUN_TEST(test_shared_str_parking_contexts);
    RUN_TEST(test_shared_str_faults);
    RUN_TEST(test_shared_strval_single_ops);
    RUN_TEST(test_shared_strval_block_contexts);
    RUN_TEST(test_shared_strval_parking_contexts);
    RUN_TEST(test_shared_txn);
    RUN_TEST(test_shared_qualifier);
    RUN_TEST(test_shared_bulk);
    RUN_TEST(test_shared_list);
    RUN_TEST(test_shared_list_txn);
    RUN_TEST(test_shared_snapshot);
    RUN_TEST(test_shared_snapshot_same_operand);
    RUN_TEST(test_shared_stores_in_rewinding_pass);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
