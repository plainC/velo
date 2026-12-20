/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_sums_generators.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Sum types and protocols, lazy and fallible generators, double await,
 * `parallel for`, `match` captures, lists, generics, by-ref channels and
 * region slots (the generator trace pins, the VM generator record pins and
 * the parking lazy generators are test_lang_codegen_gen_trace.c).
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

void
test_codegen_native_while_continue(void)
{
    assert_codegen("native_while_continue");
}
void
test_codegen_native_range_value(void)
{
    assert_codegen("native_range_value");
}
void
test_codegen_native_range_index_oob_faults(void)
{
    assert_codegen("native_range_index_oob_faults");
}
void
test_codegen_native_set_ops(void)
{
    assert_codegen("native_set_ops");
}
void
test_codegen_native_set_add_dedup(void)
{
    assert_codegen("native_set_add_dedup");
}
void
test_codegen_native_dict_ops(void)
{
    assert_codegen("native_dict_ops");
}
void
test_codegen_native_dict_empty_seed(void)
{
    assert_codegen("native_dict_empty_seed");
}
void
test_codegen_native_dict_missing_key_faults(void)
{
    assert_codegen("native_dict_missing_key_faults");
}
void
test_codegen_native_dict_aug_missing_faults(void)
{
    assert_codegen("native_dict_aug_missing_faults");
}
/* An INT-keyed dict (CT_DICT_II) index-assign `d[k] [op]= v` lowers natively —
 * the int-keyed mirror of the str-keyed (CT_DICT_SI) writes above. The gate and
 * emitter select velo_cgdict_ii_set/_find by the key type; the value-slot store
 * (plain =, += / -= on an int or float slot) is shared with the str-keyed path.
 * Covers insert/update/len, an empty-{} seed filled by int keys, a missing-key
 * augmented-write fault (-> E, same as the str-keyed fault), and a float value
 * slot. Each runs the generated C against the VM. */
void
test_codegen_native_dict_ii_index_assign(void)
{
    assert_codegen("native_dict_ii_ops");
    assert_codegen("native_dict_ii_empty_seed");
    assert_codegen("native_dict_ii_aug_missing_faults");
    assert_codegen("native_dict_ii_float_mutate");
}
void
test_codegen_native_method_uses_math(void)
{
    assert_codegen("native_method_uses_math");

    /* The case exists to prove the <math.h> detector scans a METHOD body, and
     * running it cannot prove that: cgrt.h includes <math.h> ITSELF and is
     * emitted for this program anyway (it is a fallible one), so a detector
     * that skipped methods would still build and still answer 4. Assert the
     * emitted TEXT — the direct `#include <math.h>` line appears only if
     * node_has_math found the round() inside the method. cgrt.h's own include
     * lives in the header, not in what we generate, so it cannot mask this. */
    char *src = velo_case("codegen", "native_method_uses_math");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char c[16384];
    emit_c_text(prog, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "#include <math.h>"),
        "the <math.h> detector did not scan the method body");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* gitea #627 (#569 S4): an Emit pair in a sequenced @extern call joins the
 * call's comma run at its own position -- f(1), the pair's f(2), f(3) --
 * and the envelope reads the hoisted temps. Before S4 the extern call was
 * not sequenced at all (C's unspecified argument order). */
void
test_codegen_emit_arg_order(void)
{
    char *src = velo_case("codegen", "emit_arg_order");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char c[32768];
    emit_c_text(prog, c, sizeof c);
    const char *a1 = strstr(c, "velo__aseq0 = (velo_user_f(");
    const char *a2 = strstr(c, "velo__aseq2 = (velo_user_f(");
    const char *a3 = strstr(c, "velo__aseq3 = (velo_user_f(");
    const char *call = strstr(c, "reg_three((int64_t)(velo__aseq0), ");
    TEST_ASSERT_NOT_NULL_MESSAGE(a1, "f(1) is not hoisted first");
    TEST_ASSERT_NOT_NULL_MESSAGE(a2, "the pair's f(2) is not hoisted");
    TEST_ASSERT_NOT_NULL_MESSAGE(a3, "f(3) is not hoisted");
    TEST_ASSERT_NOT_NULL_MESSAGE(call, "the call does not read the temps");
    TEST_ASSERT_TRUE_MESSAGE(a1 < a2 && a2 < a3 && a3 < call,
                             "the hoists are not in source order");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_cgrt_emit_env(velo__emit_ensure(), velo__aseq1, "
                  "velo__aseq2, "),
        "the envelope does not read the pair's temps");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}
/* GI 7b (review Should-fix 4): the wrapper's Emit FAN-OUT is a shape
 * nothing runnable exercises (the runnable fixtures avoid the wrapper
 * or need GLib), so its pin is textual: the wrapper SIGNATURE takes
 * the typed stub pointer + the envelope, the call-through passes the
 * BARE fn (no emit_cast declared here), and the call site hands the
 * wrapper the bare stub (the cast's one owner is whichever site the
 * call takes — push_emit_cast's rule, the review's Blocker 2). */
void
test_codegen_emit_wrapper_fanout(void)
{
    char *src = velo_case("codegen", "emit_wrapper_fanout");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char c[32768];
    emit_c_text(prog, c, sizeof c);
    /* Two probes, not one: the emitter line-wraps the signature. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "int (*velo__a1_fn)(void *)"),
        "the wrapper's Emit pair did not fan out in its signature");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "void *velo__a1_env"),
        "the wrapper's Emit pair lacks the envelope parameter");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo__a1_fn, velo__a1_env"),
        "the wrapper's call-through does not pass the pair");
    /* The emitter wraps between the stub and the env call; probe each,
     * and the BARENESS by the absence of a cast before the stub. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_chan_host_emit_stub,"),
                                 "the call site does not pass the stub");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_cgrt_emit_env(velo__emit_ensure()"),
        "the call site does not build the envelope");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(c, ")velo_chan_host_emit_stub"),
        "the call INTO the wrapper cast the stub (the wrapper owns the "
        "cast — the review's Blocker 2)");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}
void
test_codegen_native_method_uses_range(void)
{
    assert_codegen("native_method_uses_range");
}
void
test_codegen_native_match_struct(void)
{
    assert_codegen("native_match_struct");
}
void
test_codegen_native_sum_dispatch(void)
{
    assert_codegen("native_sum_dispatch");
}
void
test_codegen_native_sum_local(void)
{
    assert_codegen("native_sum_local");
}
void
test_codegen_native_sum_reassign(void)
{
    assert_codegen("native_sum_reassign");
}
void
test_codegen_native_match_any_local(void)
{
    assert_codegen("native_match_any_local");
}
void
test_codegen_native_match_struct_literal(void)
{
    assert_codegen("native_match_struct_literal");
}
void
test_codegen_native_match_int(void)
{
    assert_codegen("native_match_int");
}
void
test_codegen_native_match_dict(void)
{
    assert_codegen("native_match_dict");
}
void
test_codegen_native_match_map_empty(void)
{
    assert_codegen("native_match_map_empty");
}
void
test_codegen_native_match_map_literal(void)
{
    assert_codegen("native_match_map_literal");
}
/* A Dict[int,int] (CT_DICT_II) subject match — int keys looked up via
 * velo_cgdict_ii_find, the str-keyed mirror of native_match_map_literal. */
void
test_codegen_native_match_dict_ii(void)
{
    assert_codegen("native_match_dict_ii");
}
void
test_codegen_native_match_list(void)
{
    assert_codegen("native_match_list");
}
void
test_codegen_native_match_seq_guard(void)
{
    assert_codegen("native_match_seq_guard");
}
void
test_codegen_native_match_seq_literal(void)
{
    assert_codegen("native_match_seq_literal");
}
/* A sequence pattern's LITERAL element beyond int: a str element value-compared
 * (velo_cgstr_eq) and a float element reinterpreted before ==, via the shared
 * lower_seq_elem_literal_cmp. */
void
test_codegen_native_match_seq_typed_literal(void)
{
    assert_codegen("native_match_seq_str_literal");
    assert_codegen("native_match_seq_float_literal");
}
void
test_codegen_native_match_fallthrough(void)
{
    assert_codegen("native_match_fallthrough");
}
void
test_codegen_native_match_break_in_arm(void)
{
    assert_codegen("native_match_break_in_arm");
}
void
test_codegen_native_enum_match(void)
{
    assert_codegen("native_enum_match");
}
/* gitea #68 (enum methods): self is an int64 ordinal, by value, dispatching
 * statically on both backends — see the case's own doc for the seam. */
void
test_codegen_enum_method_basic(void)
{
    assert_codegen("enum_method_basic");
}
/* DEC-68-2: a `@flags` enum method receives the full int value, including a
 * composite that names no declared member. */
void
test_codegen_enum_method_flags_composite(void)
{
    assert_codegen("enum_method_flags_composite");
}
/* Fixpoint-inferred (unannotated) return type on an enum method; also pins
 * the task_ret_struct fix (see the case's own doc). */
void
test_codegen_enum_method_inferred_return(void)
{
    assert_codegen("enum_method_inferred_return");
}
/* Lowering gaps epic, LG-S1 (gap 3): `lst[i].field = v` / `d[k].field = v`
 * through an INDEXED receiver, admitted by attr_store_base_ok's new INDEX arm
 * and lowered by the hoisted-temp emitter arm beside the existing IDENT/ATTR
 * double-lowering. Each pin is a differential (assert_codegen compiles and
 * RUNS the emitted C, diffing it against the VM), which is the only test that
 * can see a re-evaluated index or a wrong fault order — a type-check-only
 * test proves nothing here. */
void
test_codegen_native_attr_store_index_const(void)
{
    assert_codegen("native_attr_store_index_const");
}
void
test_codegen_native_attr_store_index_dict(void)
{
    assert_codegen("native_attr_store_index_dict");
}
/* THE TEETH: an index with an observable side effect. Before DEC-LG-4, the
 * only way to admit an INDEX receiver here was the existing arm's own
 * double-lowering, which would evaluate the index twice; the hoisted temp
 * this arm introduces evaluates it once. */
void
test_codegen_native_attr_store_index_side_effect(void)
{
    assert_codegen("native_attr_store_index_side_effect");
}
void
test_codegen_native_attr_store_index_augassign_side_effect(void)
{
    assert_codegen("native_attr_store_index_augassign_side_effect");
}
void
test_codegen_native_attr_store_index_negative(void)
{
    assert_codegen("native_attr_store_index_negative");
}
void
test_codegen_native_attr_store_index_nested_attr(void)
{
    assert_codegen("native_attr_store_index_nested_attr");
}
/* Review finding (post-949fcb0a): attr_recv_has_index widened the emitter's
 * trigger past `attr->a->kind == INDEX` so `lst[i].a.b = v` — whose OWN
 * `attr->a` is an ATTR, not a direct INDEX — takes the hoisted-temp arm too,
 * rather than the plain IDENT/ATTR double-lowering re-lowering `lst[i]` a
 * second time. THE TEETH: without the widening, this diverges (idx.pop()
 * runs twice). */
void
test_codegen_native_attr_store_index_nested_attr_side_effect(void)
{
    assert_codegen("native_attr_store_index_nested_attr_side_effect");
}
void
test_codegen_native_attr_store_index_nested_attr_augassign_side_effect(void)
{
    assert_codegen("native_attr_store_index_nested_attr_augassign_side_effect");
}
/* Review finding: the OTHER two dict-key ctypes attr_store_base_ok admits
 * alongside the str-keyed native_attr_store_index_dict case — CT_DICT_II
 * (int key) and CT_DICT_STRUCT (struct key), each its own emitter branch in
 * the dict get/set helpers. */
void
test_codegen_native_attr_store_index_dict_int(void)
{
    assert_codegen("native_attr_store_index_dict_int");
}
void
test_codegen_native_attr_store_index_dict_struct_key(void)
{
    assert_codegen("native_attr_store_index_dict_struct_key");
}
/* gitea #1862: a None struct used as a Set element or Dict key faults with
 * the method-on-None message at the same position on both backends (the VM
 * segfaulted); a `P | None` proved present stays a key. */
void
test_codegen_struct_key_none(void)
{
    static const char k_msg[] = "cannot call method '__hash__' on a None value";
    assert_fault_position_msg("struct_set_none_add_faults", ".add(n)", k_msg);
    assert_fault_position_msg("struct_dict_none_key_faults", "[n] = 2", k_msg);
    assert_fault_position_msg("struct_set_none_in_faults", "if n in s", k_msg);
    assert_codegen_value("struct_set_present_optional_ok", 22);
}
/* A plain `=` runs its RHS before the receiver's out-of-range index faults
 * (execution-order.md G15): "777" prints, then the fault, on both backends. */
void
test_codegen_native_attr_store_index_oob_faults(void)
{
    assert_fault_position_msg_after("native_attr_store_index_oob_faults",
                                    ".x = rhs_effect", "777\n",
                                    "index out of range");
}
/* Lowering gaps epic, LG-S2 (gap 1 core): List[<sum type>] / List[<protocol>]
 * via an arena-minted, immutable velo_cgproto CELL riding the existing 64-bit
 * slot (ct_slot_cell names the "is this a cell" test; velo_cgproto_cell mints
 * on store; velo_cgproto_slot_get derefs on read). Each pin is a differential
 * (assert_codegen compiles and RUNS the emitted C, diffing it against the
 * VM) — the class of bug this backend is most exposed to here is a mis-cast
 * cell (a slot site keyed on ct_is_ptr(elem) treating "not a pointer" as "a
 * raw int64"), which prints a WRONG ANSWER rather than failing to compile;
 * only a differential test catches that. */
void
test_codegen_native_sum_list_for_index(void)
{
    assert_codegen("native_sum_list_for_index");
}
void
test_codegen_native_sum_list_append(void)
{
    assert_codegen("native_sum_list_append");
}
/* THE TEETH for cell IMMUTABILITY (DEC-LG-6): `a` aliases xs[0] before xs[0]
 * is REBOUND to a fresh cell; an in-place overwrite of the old cell (rather
 * than minting a new one) would corrupt `a` too. Also pins a None element
 * (DEC-LG-7: a real cell holding {NONE_TAG, NULL}) and a wildcard match arm
 * over it. */
void
test_codegen_native_sum_list_none_elem(void)
{
    assert_codegen("native_sum_list_none_elem");
}
/* print of a bare sum LOCAL and a None sum — the render walk's new CT_SUM
 * case (lower_render), whose obj==NULL check must run BEFORE any tag switch
 * (mirroring lower_any_match_arm's own None-before-tag rule) or a None
 * widened from a real variant would dispatch on its still-real tag. */
void
test_codegen_native_sum_print(void)
{
    assert_codegen("native_sum_print");
}
/* print(xs) on a List[Shape] -> "[#Circle, #Rect]": the per-element render
 * path (cg_slot_expr's new ct_is_cgproto arm) must deref the cell and
 * recurse into the same CT_SUM render case a bare sum local uses. */
void
test_codegen_native_sum_list_print(void)
{
    assert_codegen("native_sum_list_print");
}
/* gitea #547 S2 (review): the render descriptor of a wide tuple with a long
 * shape name, and of a many-variant sum, is built in an unbounded buffer --
 * fixed ones turned both programs, which emitted at the base, into an emit
 * error. */
void
test_codegen_render_desc_tuple_wide_long_name(void)
{
    assert_codegen("render_desc_tuple_wide_long_name");
}

void
test_codegen_render_desc_sum_many_variants(void)
{
    assert_codegen("render_desc_sum_many_variants");
}

/* gitea #547 S3: native reads a by-value tuple's positions through the
 * walker, each at its C member's width (the descriptor's sizeof table) -- a
 * C enum is 4 bytes, a wide enum 8, a bool 1. Absolute: a width plant reads
 * the bytes after a narrow member into the value on the native side only,
 * and the oracle line pins what both must print. */
void
test_codegen_render_tuple_enum_width(void)
{
    g_cg_expect_out = "[Dir.DOWN, 7, True, Dir.UP, Big.HUGE]\n"
                      "[[Dir.UP, False], [Dir.DOWN, True]] [Dir.DOWN, 7, True, "
                      "Dir.UP, Big.HUGE]\n";
    assert_codegen("render_tuple_enum_width");
}

/* gitea #653: a by-value tuple record of alignment 4 (a C enum beside
 * bools) renders through the body op's UNTYPED record pointer, at the top
 * level and inside a list. Absolute: a plant handing the record through the
 * int64_t column again (the pre-#653 API) renders `<value>` natively;
 * parity-ubsan runs the shape clean (the conversion itself is invisible to
 * every sanitizer: it is never dereferenced). */
void
test_codegen_render_tuple_record_unaligned(void)
{
    g_cg_expect_out =
        "[True, Dir.DOWN] [Dir.UP, True] [False, Dir.DOWN, True]\n"
        "[[False, Dir.UP], [True, Dir.DOWN]]\n";
    assert_codegen("render_tuple_record_unaligned");
}

/* gitea #547 S5 (DEC-547-6 (b)): a str or char NESTED in a rendered
 * container prints as an escaped velo literal on both backends -- `\"`,
 * `\\`, `\n`, `\t`, `\r`, `\xHH` for other control bytes and DEL, UTF-8
 * verbatim -- while a top-level str, a `__str__` result and an enum's string
 * form are written as they are. Absolute: the walker is the one copy, so a
 * wrong escape is a shared wrong answer parity cannot see. */
void
test_codegen_render_nested_str_escapes(void)
{
    g_cg_expect_out = "[\"a\\\"b\", \"x\\ny\", \"it's\", \"back\\\\slash\", "
                      "\"tab\\there\", \"cr\\r\", \"é\", \"\"]\n"
                      "top \"raw\"\\\n"
                      "[\"\\\"\", \"\\n\", \"a\", \"\\\\\"]\n"
                      "{\"k\\\"\": \"v\\t\"}\n"
                      "{\"\\\\\"}\n"
                      "[1, \"q\\\"\"]\n"
                      "[\"\\x01\\x7f\"]\n"
                      "[\"q\", with, commas] [ha\"ppy]\n";
    assert_codegen("render_nested_str_escapes");
}

/* gitea #547 S3: a `__str__` fault mid-line writes NOTHING of the line
 * (the print helper writes only with the latch clear), and the later
 * argument's `__str__` print never appears. Absolute. (Natively the walker's
 * faulted check is not observable here: a dunder entered with the latch set
 * skips its own print by the statement fault guard -- measured, a plant
 * dropping the check passes; a plant writing the line regardless fails.) */
void
test_codegen_render_fault_stops_walk(void)
{
    g_cg_expect_out = "before\n";
    assert_codegen("render_fault_stops_walk");
}

/* A list comprehension building a List[Shape] — the comprehension emitter's
 * existing lower_slot_store call falls out once the element ctype is
 * ct_slot_storable; no comprehension-specific code changed. */
void
test_codegen_native_sum_list_comprehension(void)
{
    assert_codegen("native_sum_list_comprehension");
}
/* A slice shares cells with its source list by a RAW slot copy
 * (velo_cglist_i64_slice, untouched by this slice) — safe only because a
 * cell is immutable (DEC-LG-6); this pins that the sharing is observably
 * correct, not merely that it compiles. */
void
test_codegen_native_sum_list_slice(void)
{
    assert_codegen("native_sum_list_slice");
}
/* xs.pop() on a List[Shape] reads back through the same lower_slot_read_
 * open/_close pair an index read uses (append/pop already routed through
 * lower_slot_store / lower_slot_read_open+close before this slice — only the
 * SHARED helpers needed the new ct_is_cgproto arm). */
void
test_codegen_native_sum_list_pop_matched(void)
{
    assert_codegen("native_sum_list_pop_matched");
}
/* DEC-LG-2: List[<protocol>] rides the identical cell — once the element is
 * ct_slot_storable, ct_is_native admits the list as a param/local, and
 * protocol dispatch (is_dispatch on the receiver's ctype) never sees the
 * list at all. A quick smoke, not a full census (LG-S4 owns that). */
void
test_codegen_native_protocol_list_dispatch(void)
{
    assert_codegen("native_protocol_list_dispatch");
}
/* A List[<protocol>] STRUCT FIELD, iterated inside a method — the exact
 * shape tests/system/run_tests.py's `why_not_native_for_iterable_elem` used
 * to pin as a DECLINE (the XG3 backstop's one reachable case) before LG-S2:
 * struct_fields_native's ct_is_native(fct) now admits it, so it falls out
 * natively. This differential pin is what replaces that decline assertion
 * (a system-test pattern match on --why-not-native text cannot RUN the
 * emitted C the way assert_codegen does, so the replacement lives here). */
void
test_codegen_native_protocol_list_struct_field(void)
{
    assert_codegen("native_protocol_list_struct_field");
}
/* LG-S4 (gap2): a List[<protocol>] plain function PARAMETER — an ORDINARY
 * call, not a spawn/boundary crossing, so DEC-LG-8's named decline
 * ("a list/dict of a sum/protocol type does not cross a spawn argument
 * boundary yet") does not apply here and the census confirmed it does not
 * fire: ct_is_native already admits List[Shape] as CT_LIST_I64 (LG-S2), and
 * a same-task call passes the arena pointer through unchanged, minting no
 * new cell and copying nothing. */
void
test_codegen_native_protocol_list_param(void)
{
    assert_codegen("native_protocol_list_param");
}
/* LG-S4 (gap2b): dispatch on a protocol element read back through BOTH slot
 * read paths in one program — the for-loop binding
 * (lower_list_elem_read) and an explicit indexed read (cg_slot_expr) —
 * so a divergence between the two deref sites cannot hide behind only ever
 * exercising one of them. */
void
test_codegen_native_protocol_list_local_indexed_dispatch(void)
{
    assert_codegen("native_protocol_list_local_indexed_dispatch");
}
/* LG-S4 (gap2): a None element in a List[<protocol>] reaching `s.area()`
 * dispatch must fault identically on both backends. The dispatch helper's
 * own `velo__obj == NULL` guard (emit_native_dispatch_helpers,
 * pre-dating this slice) already covers a cell-sourced None exactly as it
 * covers a plain None local — this pin is what proves it, not a fix. */
void
test_codegen_native_protocol_list_none_elem_dispatch_faults(void)
{
    assert_codegen("native_protocol_list_none_elem_dispatch_faults");
}
/* Review finding: every other new pin's variants are __str__-less, so only
 * the CT_SUM render arm's OPAQUE branch ever ran. This exercises the
 * __str__ branch too — the one that mints the typed cast and the full
 * arena/files/chans/sockets/err calling convention, the likelier place to
 * emit bad C — mixed with an opaque variant and a None element in the SAME
 * list, so all three lower_render_struct_body arms run in one program. */
void
test_codegen_native_sum_print_str_method(void)
{
    assert_codegen("native_sum_print_str_method");
}
/* Review finding: the dict-literal VALUE gate checked each value's OWN
 * ctype (ctype_of(val)), which is CT_OTHER for a bare `None` regardless of
 * the dict's declared value type — a Dict[str, Shape] literal with a None
 * value declined even though the same shape's non-None form and the
 * list-literal's identical None form both already lowered. Fixed by
 * checking a None value against the dict's VALUE ctype instead. */
void
test_codegen_native_sum_dict_none_literal(void)
{
    assert_codegen("native_sum_dict_none_literal");
}
/* Same bug, the `d[k] = v` INDEX-ASSIGN gate: it checked ctype_of(n->b) (the
 * RHS's own type) rather than the dict's declared value ctype
 * (container_elem_ctype(n->a->a)) — the exact asymmetry the list index-
 * assign arm never had (it already keyed on the container's elem type). */
void
test_codegen_native_sum_dict_none_assign(void)
{
    assert_codegen("native_sum_dict_none_assign");
}
/* backlog #26 note (b): extending check_seq_literal's drive-from-annotation
 * rule to a plain (non-generic) STRUCT — `List[Node] = [Node(1), None]` was
 * wrongly rejected ("no common type") before this pin's fix, even though the
 * sum/protocol equivalent already worked; None fits a struct slot exactly as
 * it fits a sum/protocol one, so the same drive applies. */
void
test_codegen_native_struct_list_none_element(void)
{
    assert_codegen("native_struct_list_none_element");
}
/* LG-S6/DEC-LG-8: a List[<sum>] now crosses a task boundary via a
 * per-element dup (velo_cglist_proto_dup, routed through container_dup_fn) —
 * each cell is re-minted in the DESTINATION arena via velo_cgproto_copy, never
 * the source cell pointer, which would otherwise dangle once the child's
 * arena is freed. RETIRED the two DECLINE assertions this slice used to pin
 * here (test_codegen_declines_sum_list_spawn_arg / _await_result): both
 * shapes now lower, so the differential (assert_codegen — compiles AND runs
 * both backends, diffs) is the real pin; a bare compile-fails check would be
 * asserting the wrong thing now. `tools/parity-asan.sh` on both (and the
 * struct-field / channel / protocol variants below) is the UAF check a
 * differential compiled WITHOUT a sanitizer cannot see. */
void
test_codegen_native_sum_list_spawn_arg(void)
{
    assert_codegen("native_sum_list_spawn_arg");
}
/* gitea #564: the DICT twin of the List[<sum>] crossing above
 * (velo_cgdict_{si,ii}_proto_dup), incl. a sum that reaches back through its
 * own dict (the Lisp environment frame). RETIRES the named decline the two
 * tests/system rows why_not_native_sum_dict_* used to pin. */
void
test_codegen_native_sum_dict_spawn_arg(void)
{
    assert_codegen("native_sum_dict_spawn_arg");
}
/* A generic implementor / generic sum variant behind a spawn result or a
 * channel element is accepted when no instance holds a Chan or TlsConn. The
 * protocol cases lower and agree with the VM on 42; the sum's boundary copy is
 * a native decline, so the VM's 42 is the pin. */
void
test_codegen_spawn_generic_implementor_result(void)
{
    assert_codegen_value("spawn_generic_implementor_result", 42);
}
void
test_codegen_spawn_generic_sum_variant_result(void)
{
    assert_codegen_declines("spawn_generic_sum_variant_result", 42);
}
void
test_codegen_chan_generic_implementor_elem(void)
{
    assert_codegen_value("chan_generic_implementor_elem", 42);
}
void
test_codegen_native_sum_dict_await_result(void)
{
    assert_codegen("native_sum_dict_await_result");
}
void
test_codegen_native_sum_dict_int_key_spawn_arg(void)
{
    assert_codegen("native_sum_dict_int_key_spawn_arg");
}
void
test_codegen_native_sum_dict_cycle_spawn_arg(void)
{
    assert_codegen("native_sum_dict_cycle_spawn_arg");
}
void
test_codegen_native_sum_dict_shared_spawn_arg(void)
{
    assert_codegen("native_sum_dict_shared_spawn_arg");
}
void
test_codegen_native_sum_dict_chan_send(void)
{
    assert_codegen("native_sum_dict_chan_send");
}
void
test_codegen_native_sum_dict_lambda_capture(void)
{
    assert_codegen("native_sum_dict_lambda_capture");
}
void
test_codegen_native_sum_dict_cycle_await_result(void)
{
    assert_codegen("native_sum_dict_cycle_await_result");
}
void
test_codegen_native_sum_noncopyable_sync_return(void)
{
    assert_codegen("native_sum_noncopyable_sync_return");
}
void
test_codegen_native_sum_list_await_result(void)
{
    assert_codegen("native_sum_list_await_result");
}
/* The CHANNEL twin: a Chan[List[<sum>]] send/recv, the same per-element dup
 * via container_dup_fn's cgproto arm (chan_elem_crosses_boundary_ok's
 * `default:` arm already delegates to container_crosses_boundary_ok, so no
 * channel-specific gate change was needed — this is a differential
 * confirmation of that delegation, not new emitter code). */
void
test_codegen_native_sum_list_chan_boundary(void)
{
    assert_codegen("chan_byref_list_of_sum");
}
/* The PROTOCOL twin (gap 2's own boundary, DEC-LG-8's rationale names
 * `protocol_spawn_arg` as one of the scalar arc's three examples): a
 * List[<protocol>] spawn argument, where "every struct that could sit behind
 * the {tag, obj}" is an OPEN set (cgproto_type_boundary_copyable's protocol
 * arm), unlike a sum's fixed variant list. */
void
test_codegen_native_protocol_list_spawn_arg(void)
{
    assert_codegen("native_protocol_list_spawn_arg");
}
/* The STRUCT-FIELD twin (item 5 of the LG-S6 census): a
 * `struct Bag { items: List[<sum>] }` crossing AS a spawn argument — not the
 * struct-as-LOCAL shape LG-S5 already pinned (native_sum_list_struct_field),
 * but the struct's OWN generated velo_cguser_Bag___I___copy needing to
 * deep-copy the field through velo_cglist_proto_dup. Found this needs the SAME
 * predicate widening (struct_decl_boundary_copyable_rec's container arm already
 * delegates to container_crosses_boundary_ok_rec) plus a FORWARD DECLARATION
 * of velo_cgproto_copy/velo_cglist_proto_dup ahead of the struct-copies pass
 * that emits Bag's own copy fn (which the struct-copies pass precedes the
 * proto-copy definitions in program order) — without it the emitted C failed
 * to compile with an implicit declaration, caught by tools/parity.sh before
 * this pin was written. */
void
test_codegen_native_sum_list_struct_field_spawn_arg(void)
{
    assert_codegen("native_sum_list_struct_field_spawn_arg");
}
/* Review Should-fix: the SPAWN-ARG direction above has no UAF teeth by
 * construction (the parent outlives the child, so a raw slot copy would be
 * benign there too — measured ASan-clean with the fix reverted). This is the
 * AWAIT-result direction, where the deep copy is load-bearing: the child's
 * arena (holding the ORIGINAL cells) is torn down at its own terminate,
 * which completes before this resumes, so dereferencing a field element
 * after the await is the toothed shape for the struct-field axis. */
void
test_codegen_native_sum_list_struct_field_await_result(void)
{
    assert_codegen("native_sum_list_struct_field_await_result");
}
/* LG-S6, the axis LEFT declining -- since gitea #564 only the STRUCT-keyed
 * Dict[Pt, <sum>] spawn argument (the str- and int-keyed dicts cross through
 * velo_cgdict_{si,ii}_proto_dup, pinned positively by native_sum_dict_*).
 * CT_DICT_STRUCT has no per-value dup -- the keyed table's value slots would
 * cross RAW, a cell POINTER dangling once the child's arena is freed -- so
 * container_crosses_boundary_ok_rec still answers false and
 * container_elem_is_cgproto still names the refusal ahead of the funnel's
 * generic message. Hand-written (not an assert_codegen @case): a
 * decline is not a differential. */
void
test_codegen_declines_sum_dict_spawn_arg(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@derive[eq, hash]\n"
                      "struct Pt:\n"
                      "    x: int\n"
                      "struct Circle:\n"
                      "    r: int\n"
                      "struct Rect:\n"
                      "    w: int\n"
                      "    h: int\n"
                      "type Shape = Circle | Rect\n"
                      "task area_of(s: Shape) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    match s:\n"
                      "        case Circle(r):\n"
                      "            return r * r\n"
                      "        case Rect(w, h):\n"
                      "            return w * h\n"
                      "        case _:\n"
                      "            return 0\n"
                      "task total(shapes: Dict[Pt, Shape]) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return area_of(shapes[Pt(1)])\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    xs: Dict[Pt, Shape] = {Pt(1): Circle(3)}\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn total(xs) inside d\n"
                      "        r = await h\n"
                      "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(
        VELO_SUCCESS, crc,
        "a Dict[Pt, <sum type>] spawn argument must decline (no "
        "per-value dup has been built), not cross the boundary with a raw "
        "slot dup");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
/* Same axis, the `await` RESULT side. */
void
test_codegen_declines_sum_dict_await_result(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@derive[eq, hash]\n"
                      "struct Pt:\n"
                      "    x: int\n"
                      "struct Circle:\n"
                      "    r: int\n"
                      "struct Rect:\n"
                      "    w: int\n"
                      "    h: int\n"
                      "type Shape = Circle | Rect\n"
                      "task make_shapes() -> Dict[Pt, Shape]:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return {Pt(1): Circle(3), Pt(2): Rect(4, 5)}\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut n: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn make_shapes() inside d\n"
                      "        xs: Dict[Pt, Shape] = await h\n"
                      "        n = len(xs)\n"
                      "    return n\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(
        VELO_SUCCESS, crc,
        "a Dict[Pt, <sum type>] await result must decline (no per-value "
        "dup has been built), not cross the boundary with a raw slot dup");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
/* LG-S6 SCOPE FINDING: a `select` case capturing a List[<sum>] future must
 * STILL decline — not because of the cgproto element (LG-S6 covers that axis
 * for a spawn arg / await result / channel), but because native_select_ok
 * admits no CONTAINER capture at all yet (List/Set/Dict/struct), sum/protocol
 * element or not — "its capture would need the container/struct C type + the
 * same by-ref plumbing, a wider step" (native_select_ok's own comment,
 * predating this slice). Confirms LG-S6 did not accidentally widen this via
 * the container_crosses_boundary_ok_rec change (native_select_ok never calls
 * it). Hand-written: a decline is not a differential. */
void
test_codegen_declines_sum_list_select_capture(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "struct Circle:\n"
                      "    r: int\n"
                      "struct Rect:\n"
                      "    w: int\n"
                      "    h: int\n"
                      "type Shape = Circle | Rect\n"
                      "task make_shapes() -> List[Shape]:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return [Circle(3), Rect(4, 5)]\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut n: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn make_shapes() inside d\n"
                      "        select:\n"
                      "            case xs = await h:\n"
                      "                n = len(xs)\n"
                      "    return n\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(
        VELO_SUCCESS, crc,
        "a `select` case capturing a List[<sum type>] future must decline — "
        "select captures no container future yet, LG-S6 or otherwise");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
/* Lowering gaps epic, LG-S3 (gap 1, async and generator walkers): the async
 * `for`/`coop for` element bind and the generator's own element bind both
 * call the SAME lower_list_elem_read the sync path uses
 * (codegen_async.c:5201, :8538), so a List[Shape] was expected to fall out
 * free rather than need a new arm — pinned, not assumed, per the design
 * doc's own instruction. The risk a differential run can catch that a mere
 * compile cannot: an ELEMENT CELL minted before a park must still be valid
 * after it, which is sound here because the cells live in the task's own
 * embedded arena (freed only at terminate, never touched by a park) — a
 * `parity-asan.sh` run on every one of these confirmed no cross-park UAF. */
void
test_codegen_native_sum_list_domain_park(void)
{
    assert_codegen("native_sum_list_domain_park");
}
void
test_codegen_native_sum_list_async_for_sleep(void)
{
    assert_codegen("native_sum_list_async_for_sleep");
}
void
test_codegen_native_sum_list_coop_for_sleep(void)
{
    assert_codegen("native_sum_list_coop_for_sleep");
}
void
test_codegen_native_sum_list_generator(void)
{
    assert_codegen("native_sum_list_generator");
}
void
test_codegen_native_sum_list_none_async_for(void)
{
    assert_codegen("native_sum_list_none_async_for");
}
void
test_codegen_native_sum_list_spawn_await_holds_list(void)
{
    assert_codegen("native_sum_list_spawn_await_holds_list");
}
/* Lowering gaps epic, LG-S5 (the siblings on ct_slot_cell): the II-dict twin
 * of native_sum_dict_none_literal/_assign's SI-dict pins — the container
 * VALUE arm (`ct_slot_cell`/`ct_is_cgproto`) is the SAME code for both key
 * kinds, so this is a differential confirmation, not new emitter work. */
void
test_codegen_native_sum_dict_int_literal(void)
{
    assert_codegen("native_sum_dict_int_literal");
}
void
test_codegen_native_sum_dict_int_assign(void)
{
    assert_codegen("native_sum_dict_int_assign");
}
/* LG-S5, nb2: a HETEROGENEOUS Tuple[Shape, int] — the REAL finding of this
 * slice. Two separate gaps, both upstream of the container-slot machinery
 * LG-S2 already taught: ctype_of_type's per-shape-tuple admission switch
 * never listed CT_SUM/CT_PROTOCOL (so the whole tuple type degraded to
 * CT_OTHER before any literal/read gate ran), and the heterogeneous-tuple
 * LITERAL gate's per-position ctype comparison had only the int->float
 * widening exception, never a struct/None-into-cgproto one (the emitter's
 * lower_native_expr_to already performed that widening for every OTHER
 * slot; this gate was the one caller that never let it through). A THIRD
 * site needed the token: emit_ct_token (the tuple typedef's per-position
 * STREAMED namer) had no CT_SUM/CT_PROTOCOL case, only CT_STRUCT/CT_ENUM/
 * CT_FILE/CT_SOCKET — added as one shared "proto" token, deliberately NOT
 * added to the BUFFERED namer (ct_token_buf, which backs tup_cname_buf):
 * that refusal is what keeps a cgproto tuple position from crossing a task
 * boundary until LG-S6 gives it a per-element dup (test_codegen_declines_
 * sum_tuple_spawn_arg below pins that this still holds). */
void
test_codegen_native_sum_tuple_shape_int(void)
{
    assert_codegen("native_sum_tuple_shape_int");
}
/* LG-S5 review Should-fix: the literal-build gate's admission is an OR of
 * two conditions (struct element, or a bare None) and every other pin only
 * exercised the struct half — this is the None half. */
void
test_codegen_native_sum_tuple_shape_int_none(void)
{
    assert_codegen("native_sum_tuple_shape_int_none");
}
/* LG-S5 review Blocker, fixed: two structurally distinct cgproto-bearing
 * tuple shapes of the same arity (two different sum types at position 0)
 * must emit two DISTINCT typedefs, not collide on a shared token — see
 * emit_ct_token's CT_SUM/CT_PROTOCOL arm. Before the fix this program's
 * generated C failed to compile with "conflicting types for
 * 'velo_cgtup2_proto_i64'" while the gate/checker admitted it and --emit-c
 * exited 0 — the silent-miscompile class assert_codegen exists to catch
 * (it compiles AND runs the emitted C, unlike an emission-only check). */
void
test_codegen_native_sum_tuple_two_distinct_shapes(void)
{
    assert_codegen("native_sum_tuple_two_distinct_shapes");
}
/* LG-S5: a UNIFORM Tuple[Shape, Shape] is a List[Shape] under the hood
 * (representation is not semantics) — already free via LG-S2, no new code;
 * a differential confirmation. */
void
test_codegen_native_sum_tuple_shape_shape(void)
{
    assert_codegen("native_sum_tuple_shape_shape");
}
/* LG-S5, gap1h — the json/DAP v2 unblock (docs/dap-design.md fact 3): a
 * struct field typed List[<sum type>] (not protocol — native_protocol_
 * list_struct_field already pinned that half). struct_fields_native asks
 * ct_is_native(field_ctype), and List[Shape] has been CT_LIST_I64 since
 * LG-S2, so this needed no struct-field-gate change at all — a
 * differential confirmation that the exact shape dap-design.md's probe
 * declined (`struct JArr: items: List[Json]`) now falls out. */
void
test_codegen_native_sum_list_struct_field(void)
{
    assert_codegen("native_sum_list_struct_field");
}
void
test_codegen_native_closures(void)
{
    assert_codegen("native_closures");
}
/* gitea #558 (#567 S1): a helper that names a helper defined AFTER it -- an
 * outer lambda building an inner one (with and without a capture), a lambda
 * body naming a task's thunk -- compiles through the prototype block. Every
 * row is absolute (the expected stdout), not only a diff against the VM. */
void
test_codegen_native_closure_helper_order(void)
{
    assert_codegen_out("native_closure_nested_lambda_arg", "7\n");
    assert_codegen_out("native_closure_nested_lambda_captures", "20\n");
    assert_codegen_out("native_closure_thunk_in_lambda", "7\n");
}
/* gitea #341 (#567 S0): the capture set is the shared plan's on both
 * backends -- a nested lambda's parameter shadowing an enclosing local is no
 * capture (the env field was unused, -Werror), and a match-arm capture read
 * by a lambda is typed by the checker's stamp (it was an undeclared C name).
 * Both absolute. */
void
test_codegen_native_lambda_capture_plan(void)
{
    assert_codegen_out("native_lambda_nested_param_shadows_local", "4 7\n");
    assert_codegen_out("native_lambda_captures_match_arm", "15\n");
}
/* #567 S1: the lambda / task-value registry is a growable array, so a 65th
 * lambda and a 65th task value lower (the 64-entry array declined). */
void
test_codegen_native_closure_registry_past_64(void)
{
    assert_codegen_out("native_closure_registry_past_64", "4290\n");
}
/* #567 S2 (gitea #101): THE TYPED FUNCTION-VALUE ABI. A function value of
 * any signature whose parameters, return and captures are native value
 * types lowers through a per-signature `velo_cgfn_<m>` / `velo_cgclosure_<m>`
 * typedef pair (docs/function-values-design.md §3.2) -- before S2 only
 * `(int) -> int` with int captures did. Every row is ABSOLUTE (the expected
 * stdout), as the design's S2 proof column requires: a diff against the VM
 * alone cannot tell a double punned through int64 bits from a double, and
 * the C compiler checks each helper's head against the typedef. The cases'
 * own header is in tests/lang_cases/codegen/11_function_values.velo. */
void
test_codegen_function_values_typed_abi_params_returns(void)
{
    assert_codegen_out("fv_two_params", "42\n");
    assert_codegen_out("fv_zero_params_capture_snapshot", "1\n");
    assert_codegen_out("fv_str_param_return", "hi!\n");
    assert_codegen_out("fv_float_param_return", "5\n");
    assert_codegen_out("fv_bool_param_return", "False True\n");
    assert_codegen_out("fv_struct_param", "7\n");
    assert_codegen_out("fv_struct_return", "5 10\n");
    assert_codegen_out("fv_list_param_return", "[1, 2] 103\n");
    assert_codegen_out("fv_enum_param", "0 1\n");
    assert_codegen_out("fv_str_int_mixed", "v-7\n");
    /* gitea #802 M4: a `(mut T) -> R` type lowers like any other. */
    assert_codegen_out("fv_mut_param_types", "2 1\n1\n2 2\n3 [1, 9, 9]\n");
}
void
test_codegen_function_values_typed_captures(void)
{
    assert_codegen_out("fv_capture_str", "4\n");
    assert_codegen_out("fv_capture_list", "20 30\n");
    assert_codegen_out("fv_capture_float_bool", "3\n");
    assert_codegen_out("fv_capture_struct", "22\n");
    assert_codegen_out("fv_compose", "50\n");
}
void
test_codegen_function_values_task_values_and_nesting(void)
{
    assert_codegen_out("fv_task_value_two_params", "42\n");
    assert_codegen_out("fv_task_value_str", "hey!\n");
    /* gitea #659: a task read as a value ONLY in a parameter default --
     * the closure registry walks the defaults, so its thunk exists. */
    assert_codegen_out("fv_task_value_only_in_default", "2:11\n5:44\n");
    assert_codegen_out("fv_nested_fn_type", "42\n");
    assert_codegen_out("fv_print_function", "<function>\n<function> 1\n");
}
/* Two signatures share one ctype (CT_FUNC), so a local's identity is its
 * SHAPE (local_decl_represents): a name re-bound at another signature, and
 * two match captures of one name, each get their own C local. A struct
 * field holding a function value lowers (the typedef block precedes the
 * struct definitions and forward-declares a struct position). */
void
test_codegen_function_values_identity_and_fields(void)
{
    assert_codegen_out("fv_rebind_other_signature", "2\na!\n");
    assert_codegen_out("fv_match_capture_other_signature", "42\nabab\n");
    assert_codegen_out("fv_field_float_fn", "4.5\n");
    assert_codegen_out("fv_field_recursive_node", "15\n");
    assert_codegen_out("fv_list_of_struct_with_fn_field", "45\n");
    /* A protocol method's signature registers its typedef (it lowered
     * before S2; the first cut cg_failed on it). */
    assert_codegen_out("fv_protocol_method_fn_param", "42\n");
    /* A struct argument into a sum / protocol parameter of a call through
     * a value is wrapped like a task call's. */
    assert_codegen_value("fv_sum_arg_conversion", 32);
    /* None into a sum / protocol parameter and an int into a float one
     * (gitea #1861): absolute, so a wrong conversion cannot hide in a diff
     * both sides share. */
    assert_codegen_out("fv_none_and_int_arg_conversion",
                       "-6 4 9 16\n3.5 0.25 3\n");
    assert_codegen_out("fv_parks_arg_conversion", "5.5 5 6\n");
}
/* The declines that remain after S2, each NAMED (gitea #617): a None return
 * and a fallible return read as a value. The VM value is pinned beside the
 * decline so a later widening lands as a parity case, not a silent flip. */
void
test_codegen_function_values_named_declines(void)
{
    assert_codegen_declines("fv_decline_none_return_value", 1);
    assert_codegen_declines("fv_decline_fallible_value", 1);
}
/* #567 S3: THE RECORD. A function value is a POINTER to closure.h's
 * {owner, layout, fn, slots[]} record on both backends (design §3.1), so it
 * rides a List / Dict slot, a tuple position and a struct field as one
 * 8-byte word -- p09 / p11 / p24 of the design's census, newly native. Every
 * row is ABSOLUTE: fv_list_of_capturing_funcs reads five records' captures
 * back after all five were minted (a record minted short, or a capture
 * stored by the wrong kind, prints the wrong numbers on the VM, which the
 * diff alone would only call a disagreement); fv_capture_kinds walks every
 * capture kind through the slot codec (a bare word, a pointer, a sum's
 * inline cell); fv_call_value_eval_order pins that the callee is read ONCE
 * and FIRST (velo_cgcall_<m> plus the shared sequencer). */
void
test_codegen_function_values_record_slots(void)
{
    assert_codegen_out("fv_list_of_funcs", "16\n");
    assert_codegen_out("fv_dict_value_funcs", "42\n");
    assert_codegen_out("fv_float_funcs_dict_tuple", "2.5\n");
    assert_codegen_out("fv_tuple_func_position", "15\n");
    assert_codegen_out("fv_list_of_capturing_funcs",
                       "700\n701\n702\n703\n704\n");
    assert_codegen_out("fv_container_ops",
                       "66 5\n4 2\n[<function>, <function>, <function>, "
                       "<function>, <function>]\n15 6 2\ndbl 3\ninc 2\n");
    assert_codegen_out("fv_capture_kinds",
                       "7 2.5 True z hi 1 3 3 four 1 101\nq2\n");
    assert_codegen_out("fv_call_value_eval_order",
                       "callee a\narg 4\n40\narg 9\narg 2\n7\n");
    assert_codegen_out("fv_generic_field_and_tuple_return", "42\n20\n10\n");
}
/* #567 S5: the checker's holes. Each newly accepted shape is an ABSOLUTE
 * row (both backends fold the typing in the one checker, so a diff alone
 * could not see a wrong answer). F8 (gitea #622): an expected function
 * type's RETURN flows into the lambda body -- a nested lambda infers its
 * params from it (closures_6, a task's declared `-> (int) -> (int) -> int`),
 * and a container literal body is typed by it (a sum-element list, an
 * empty list). */
void
test_codegen_function_values_checker_holes(void)
{
    assert_codegen_out("fv_nested_lambda_expected_return", "30\n120 103\n");
    assert_codegen_out("fv_lambda_body_typed_by_expected_return", "21 0\n");
    assert_codegen_out("fv_lambda_body_typed_empty_set_dict", "0 0 1 0\n");
    /* F6 (gitea #620): `o.f(x)` on a function-typed field resolves
     * field-before-method -- a call through the field's value. */
    assert_codegen_out("fv_field_call", "7 14\n42 3\n9\n");
    /* A FAULTED callee expression (a None receiver's field, an index out of
     * range) yields a NULL record natively; velo_cgcall_<m> returns the
     * zero instead of calling through it, so both backends fault at the
     * read with one message (native SEGFAULTED). */
    assert_fault_position_msg("fv_call_value_none_field_receiver",
                              "print(o.f(1))", "field access on None");
    assert_fault_position_msg("fv_call_value_index_out_of_range",
                              "print(fs[0](1))", "index out of range");
    /* F5 (gitea #619): generic unification through a function signature,
     * and generic structs at two function types (methodful: two clones the
     * descriptor tells apart; methodless: two native specializations). */
    assert_codegen_out("fv_generic_function_params",
                       "42 4\n3 a!!\n4 2 q? 3 r?\n");
    assert_codegen_out("fv_generic_methodless_struct_two_function_types",
                       "2 a!\n");
    /* gitea #668: a generic struct field typed as a function of its type
     * parameter lowers natively: two instantiations of one struct, a
     * two-parameter map field, a nested generic, a capturing lambda in the
     * slot and a store into the field; then a List and a Dict of such
     * functions, a list of the structs and a copy across a spawn. */
    assert_codegen_out("fv_generic_struct_function_field",
                       "2 x! 42 hey!\n42 -6\n6 4\n-5 w\n7\n");
    assert_codegen_out("fv_generic_struct_function_field_containers",
                       "5 8 -3 2\n23\n13\n");
    assert_codegen_out("fv_generic_struct_function_field_empty_first", "4\n");
    /* gitea #831: no unresolved stamp -- the expected type binds, a deferred
     * lambda waits for its binding, an empty literal is re-typed. */
    assert_codegen_out("fv_unresolved_expected_binds", "4 7 3 0 1 2 9\n");
    assert_codegen_out("fv_unresolved_ctor_lambdas", "5 20\n");
    assert_codegen_out("fv_unresolved_task_lambdas", "6 40 8\n");
    assert_codegen_out("fv_unresolved_nested", "3 5 6 1 3\n");
    /* gitea #1026: a call through a function value types its arguments
     * against the signature (an empty literal, a lambda). */
    assert_codegen_out("fv_value_call_args_take_param_types", "0 1 10 2 7\n");
    /* gitea #1384: a task named as a value inside a method body. */
    assert_codegen_out("fv_task_value_in_method",
                       "3\n[3, 2, 1]\n1\n10\n12\n14\n18\n6\n");
    /* gitea #660: a call through an element of a call's result. */
    assert_codegen_out("fv_call_through_indexed_call_result", "2 40 21\n");
    /* gitea #658 / #669: declared without a value, assigned on every path
     * -- lowered natively (the hoisted zero local; the checker proves the
     * assignment). Scalars, struct, List, str, float, function; sum / enum
     * / tuple locals, match arms, a method, a loop body, an async frame. */
    assert_codegen_out("fv_declared_then_assigned_every_path", "42\n");
    assert_codegen_out("unset_decl_every_path_value_kinds", "42 7 1 bb 2.5\n");
    assert_codegen_out("unset_decl_never_touched", "1\n");
    assert_codegen_out("unset_decl_arms_methods_async_frame",
                       "0 0\n1 10\n2 20\n9 green other [2, \"y\"]\n9 9\n"
                       "5 4\n");
    /* gitea #666: a lambda parameter default (bare, in a list literal,
     * nested), each used and overridden; the capture-less record is
     * static and the plan reports the default's lambda under its task. */
    assert_codegen_out("fv_lambda_param_default", "30 4 40\n16 0\n307 -4\n");
    /* gitea #654: a lambda ADOPTS the expected return -- struct -> sum and
     * int -> float through a lambda passed to a task and stored in a List,
     * struct -> protocol, None -> sum / struct, a task's declared return;
     * converted at the lambda's own return (native: lower_native_expr_to
     * the helper's return ctype; VM: the body's I2F). */
    assert_codegen_out("fv_lambda_adopts_return",
                       "12 25\n7.5 14\n15\n2.75 1.5\ndog rex\nTrue 16\n");
}

/* A lambda in a struct method lowers: each non-generic struct method
 * registers its lambdas under the method. method_lambdas
 * (154_method_lambdas.velo) covers captures of self, a parameter and a
 * local, a returned and a nested closure, a parking method, a Domain body, a
 * generator method and a generic struct's instantiations. */
void
test_codegen_function_values_record_declines(void)
{
    assert_codegen_value("fv_lambda_in_method", 12);
    assert_codegen_out("method_lambdas",
                       "12 14 13 [3, 6, 9] n-z 42 6 15\n7\n4 5\n16 18\n"
                       "4\n5\n1 s 2.5 4 4\n");
    /* #567 S4: the four container crossings this test used to pin as
     * declines now LOWER (the FUNC row) -- their rows moved to
     * test_codegen_function_values_crossing. */
}

/* #708 -- CROSSING ALIASING (tests/lang_cases/codegen/27_crossing_alias.velo):
 * a List / Set / Dict reachable by two paths inside one crossing value copies
 * ONCE, as the VM's cow_map does, so the alias survives the crossing: struct
 * fields, a list of structs sharing an inner list, nested structs, a tuple of
 * one struct twice, over a spawn argument, an await result and a channel send.
 * Absolute rows: the second count of each pair equals the first. The control
 * row pins that two separate ARGUMENTS stay independent. PLANT: drop the
 * seen-map lookup from the container-field arm (emit_native_struct_copy_
 * fields) or the struct_has_container_field disjunct -> every row but the
 * control prints the second count one short. */
void
test_codegen_crossing_alias(void)
{
    assert_codegen_out("alias_struct_fields_spawn_arg", "2 2\n2\n");
    assert_codegen_out("alias_list_of_structs_spawn_arg", "2 2\n2\n");
    assert_codegen_out("alias_struct_await_result", "2 2\n");
    assert_codegen_out("alias_struct_chan_send", "2 2\n");
    assert_codegen_out("alias_nested_structs", "2 2\n2 1\n");
    assert_codegen_out("alias_dict_set_fields", "2 2 2 2\n2 1\n");
    assert_codegen_out("alias_tuple_of_one_struct", "2 2 2\n2\n");
    assert_codegen_out("alias_two_args_independent", "2 1\n1\n");
    /* #728: the container-of-reference kinds. PLANT: drop the
     * velo_cgseen_put (or get) from a container __rec worker
     * (emit_native_container_copy_one, push_container_fn_dup,
     * emit_native_proto_list_dup) -> the matching row prints `2 1`. */
    assert_codegen_out("alias_list_of_struct_fields_spawn_arg", "2 2\n2\n");
    assert_codegen_out("alias_list_of_struct_await_result", "2 2\n");
    assert_codegen_out("alias_list_of_struct_chan_send", "2 2\n");
    assert_codegen_out("alias_dict_of_struct_fields_spawn_arg", "2 2\n2\n");
    assert_codegen_out("alias_list_of_sum_fields_spawn_arg", "2 2\n2\n");
    assert_codegen_out("alias_list_of_fn_fields_spawn_arg", "2 2\n2\n");
    assert_codegen_out("alias_list_of_struct_cycle", "3 3\n3\n");
    assert_codegen_out("alias_capture_list_of_struct_two_closures", "33 2\n");
    /* #729: a Set[W] FIELD (field_ref_struct omitted CT_SET_STRUCT, so the
     * field loop assigned the pointer: the child grew the PARENT's set), plus
     * the Dict[int, W] and EMPTY-container rows #728 fixed unpinned. PLANT:
     * drop CT_SET_STRUCT from field_ref_struct -> the spawn row prints
     * `2 2\n2 2`, await/chan rows lose the alias or the original grows. */
    assert_codegen_out("alias_set_of_struct_fields_spawn_arg", "2 2\n2 1\n");
    assert_codegen_out("alias_set_of_struct_await_result", "2 2\n");
    assert_codegen_out("alias_set_of_struct_chan_send", "2 2\n1\n");
    assert_codegen_out("alias_dict_int_of_struct_fields_spawn_arg",
                       "2 2\n2 1\n");
    assert_codegen_out("alias_empty_list_of_struct_fields_spawn_arg",
                       "1 1\n1 0\n");
    assert_codegen_out("alias_empty_dict_of_struct_fields_spawn_arg",
                       "1 1\n1 0\n");
}

/* #567 S4 -- THE FUNC CROSSING ROW (docs/function-values-design.md §3.4):
 * a function value crosses a spawn argument (E1), an await result (E5), a
 * sync-call result (E4) and rides a struct field / List / Dict that crosses,
 * COPIED by its captures on both backends. Every row is ABSOLUTE (the VM
 * used to SHARE a spawn-arg closure and fail every result crossing at run
 * time; a diff-only row would have accepted a shared pair). PLANTS, each
 * caught here: the VM spawn snapshot skipping VELO_LANG_FUNC (SHARE) ->
 * fv_spawn_func_heap_capture prints "4 4"; the VM deepcopy FUNC arm
 * returning false -> fv_await_func_result fails at run time; native's E1 /
 * E4 / E5 admits dropped -> the native side declines and the absolute row's
 * compile fails; the per-lambda _copy sharing a capture -> ASan / a wrong
 * answer in fv_spawn_func_heap_capture. The two declines are the shapes
 * S4 leaves NAMED: a select capture (the struct asymmetry) and a capture
 * whose type is not boundary-copyable (a tuple with a function position
 * lowers since #709). */
void
test_codegen_function_values_crossing(void)
{
    /* The four EMPTY-container crossings this file pinned as declines before
     * S4 (a List / Dict / struct-held List of function values as a spawn
     * argument, a List as an await result): the flip made visible. */
    assert_codegen_value("fv_spawn_list_arg_empty", 7);
    assert_codegen_value("fv_spawn_dict_arg_empty", 8);
    assert_codegen_value("fv_spawn_struct_field_list_arg_empty", 9);
    assert_codegen_value("fv_await_list_result_empty", 10);
    assert_codegen_out("fv_spawn_func_arg", "42\n");
    assert_codegen_out("fv_spawn_func_heap_capture", "3 4\n");
    assert_codegen_out("fv_await_func_result", "6\n");
    assert_codegen_out("fv_await_func_capture_list", "20 30\n");
    assert_codegen_out("fv_sync_call_func_result", "6\n");
    assert_codegen_out("fv_spawn_struct_func_field", "40\n");
    assert_codegen_out("fv_spawn_list_funcs", "40\n");
    assert_codegen_out("fv_spawn_dict_funcs", "13\n");
    assert_codegen_out("fv_list_funcs_await", "33\n");
    assert_codegen_out("fv_compose_await", "10\n");
    assert_codegen_out("fv_struct_capture_shared", "22 1\n");
    assert_codegen_out("fv_closure_in_struct_cycle", "2\n");
    assert_codegen_out("fv_capture_str_struct_spawn", "t-x5\n");
    assert_codegen_declines("fv_decline_select_capture_func", 6);
    /* A function value crosses a synchronous call into an async callee as the
     * E1 copy when no lambda of its signature captures a container, struct
     * or array (the VM shares the record; the copy cannot be told apart);
     * one that does stays declined (gitea #1996). PLANT: admit every
     * signature in cross_sync_async_arg's FUNC arm -> the List-capture row
     * runs natively and no longer declines. */
    assert_codegen_out("fv_sync_call_func_arg", "136\n");
    assert_codegen_out("fv_sync_call_func_arg_returned", "6 10 11\n");
    assert_codegen_declines("fv_sync_call_func_list_capture_declines", 3);
    assert_codegen_value("fv_spawn_func_nested_list_capture", 2);
    /* #709: a tuple with a function position crosses (spawn arg, await
     * result) -- tup_cname_buf spells the position `f_<mangle>`. PLANT: drop
     * the CT_FUNC arm from tup_cname_buf -> both rows decline and their
     * compile fails. */
    assert_codegen_out("fv_spawn_tuple_func_position", "15\n");
    assert_codegen_out("fv_await_tuple_func_result", "10\n");
    assert_codegen_out("fv_await_eu_tuple_func_result", "10\n");
    /* Review 2's aliasing probes: a container captured twice copies ONCE
     * (the seen-map wrap; a plant that drops it reads 32), a tuple capture
     * with an aliasable position copies through `_copy__rec`, the record
     * copy's seen-map (#709: it declined before; the flat `_copy` read 201).
     * PLANT: have cg_copy_value_push's CT_TUPLE arm call `_copy` (and drop
     * its `velo__seen` tail) -> fv_capture_tuple_aliasing_struct prints 201
     * and fv_capture_tuple_func_position_shared `202 1` (a record copied
     * twice). PLANT 2: drop the tuple recursion from capture_is_struct ->
     * fv_capture_two_tuples_one_struct / _nested_ print `201 1` (the struct
     * reached only through tuples is no graph node). */
    assert_codegen_out("fv_capture_list_two_closures", "33 2\n");
    assert_codegen_out("fv_capture_list_two_names", "33\n");
    assert_codegen_out("fv_capture_tuple_aliasing_struct", "202\n");
    assert_codegen_out("fv_capture_tuple_three_positions_one_struct",
                       "202 1\n");
    assert_codegen_out("fv_capture_two_tuples_one_struct", "202 1\n");
    assert_codegen_out("fv_capture_nested_tuple_one_struct", "202 1\n");
    assert_codegen_out("fv_capture_tuple_func_position_shared", "203 1\n");
}
/* The value-task reasons: a parking task read as a value and an unused
 * None-returning field / parameter each decline by name (which must
 * decline, never cg_fail: both lowered before S2); an async re-binding at
 * another signature declined too until gitea #782 gave the async frame a
 * member per (name, identity), and now lowers. The slot rule's WIDENING
 * declines (fv_decline_widen_*) are checker rejections since gitea #643 --
 * function types are invariant -- and live in typecheck.velo as
 * function_types_widen_*. */
void
test_codegen_function_values_slot_rule_declines(void)
{
    /* A generator read as a value is a checker error since gitea #717 (the
     * typecheck.velo gen_value_* rows); its wrapper form runs on both. */
    assert_codegen_value("fv_generator_wrapper_value", 42);
#if defined(VELO_LANG_HAVE_FFI)
    /* gitea #804: a lambda body calling an @extern task bound in the VM. */
    assert_codegen_out("fv_extern_call_in_lambda", "5\n12\n4\n10\n9\n");
    assert_codegen_value("fv_extern_call_in_method_lambda", 103);
#endif
    assert_codegen_value("fv_rebind_other_signature_async", 3);
    assert_codegen_declines("fv_decline_void_field_unused", 3);
    assert_codegen_declines("fv_decline_void_param_unused", 4);
}
/* FX3 (gitea #984): a function value whose call can wait lowers natively as
 * a dispatch on its record's spawn entry -- a parking task, a lambda
 * forwarding to one (with captures), a pure value in a parks slot running in
 * place -- in a field, a list, across a spawn, with a fault and a cancel
 * mid-call. Absolute outputs, each run on both backends. */
void
test_codegen_function_values_parking(void)
{
    assert_codegen_out("fv_parking_task_value", "hi!\n");
    assert_codegen_value("fx3_parking_lambda", 2);
    assert_codegen_out("fx3_parking_lambda", "42\n");
    assert_codegen_out("fx3_parking_lambda_captures",
                       "n=501\nn=502/n=503\nmatch\n");
    assert_codegen_out("fx3_parking_value_slots", "1003\n2028\npure arm\n");
    assert_codegen_out("fx3_parking_value_crossing", "50\n40\n");
    assert_codegen("fx3_parking_value_fault");
    assert_codegen_out("fx3_parking_value_cancel", "after\n");
    assert_codegen_declines("fx3_parking_lambda_body_declines", 42);
    assert_codegen_declines("fx3_parking_value_result_shares_declines", 3);
    assert_codegen_declines("fx3_forward_return_converts_declines", 0);
    assert_codegen_declines("fx3_forward_return_widens_declines", 0);
    /* bound to a wider type, through the in-place arm and a spawned one
     * alike (gitea #1930) */
    assert_codegen_out("fx3_bind_other_type", "5\n6\n");
    assert_codegen_out("fx3_bind_converts", "2\n42\n");
    assert_codegen_out("fx3_bind_converts_kinds",
                       "top 3.5 3.5\nbig 9.223372036854776e+18\n"
                       "big 9.223372036854776e+18\nopt 3\nfloat 0.25\n"
                       "opt 43\nfloat 10.25\narea 4\nsq 5\narea 9\nsq 6\n"
                       "domain 1.5\n");
}

void
test_codegen_native_dict_key_iteration(void)
{
    assert_codegen("native_dict_key_iteration");
}
void
test_codegen_native_varargs_kwargs(void)
{
    assert_codegen("native_varargs_kwargs");
}
void
test_codegen_native_varargs_typed(void)
{
    assert_codegen("native_varargs_typed");
}
void
test_codegen_native_kwargs_typed(void)
{
    assert_codegen("native_kwargs_typed");
}
void
test_codegen_native_print_hoisted_call(void)
{
    assert_codegen("native_print_hoisted_call");
}
void
test_codegen_native_default_and_keyword_args(void)
{
    assert_codegen("native_default_and_keyword_args");
}
/* A struct field default is filled at construction (P(1) -> y=4, z=5) — the VM
 * pushes the default before MAKE_STRUCT, the C backend emits it as the omitted
 * ctor argument; the two must agree. */
void
test_codegen_struct_field_defaults(void)
{
    assert_codegen("struct_field_defaults");
}
/* A field default whose expression names a symbol must resolve in the STRUCT's
 * module, not the construction site's. This can only surface across modules
 * (the single-module case above has one module), so it needs a real sibling
 * .velo the loader imports: `lib` defines Widget with `size: int = base()` and
 * its own base()=100; the importer omits size AND declares a shadowing
 * base()=999. Both backends must fill 100 — before the module-switch fix the C
 * backend emitted the importer's base() and diverged to 999. Pure velo, so no
 * libffi gate. */
/* A one-line suite (`if n < 0: return 0`, `case 60: total += …`) parses to the
 * same block AST as the indented form, so both backends must produce identical
 * output. */
void
test_codegen_one_line_suites(void)
{
    assert_codegen("one_line_suites");
}
/* str classification methods (isdigit/isalpha/isalnum/isspace) — the VM's
 * nat_is* and the C backend's velo_cgstr_is* share the same ASCII ranges, so
 * both backends must agree. */
void
test_codegen_str_classification(void)
{
    assert_codegen("str_classification");
}
/* char classification methods (c.isdigit()/…) share the str native + BUILTIN
 * kind; the VM dispatches on the receiver's runtime tag and the C backend emits
 * velo_cgchar_* vs velo_cgstr_* by static type, so both must agree. */
void
test_codegen_char_classification(void)
{
    assert_codegen("char_classification");
}
/* A char-only program (no str anywhere) must still get the velo_cgchar_*
 * helpers (gitea #535). */
void
test_codegen_char_only_classification(void)
{
    assert_codegen("char_only_classification");
}
/* print / f-string of a char with no str anywhere (gitea #535). */
void
test_codegen_char_only_print(void)
{
    assert_codegen("char_only_print");
}
void
test_codegen_struct_field_default_cross_module(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module field-default fixture.\"\"\"\n"
        "task base() -> int:\n"
        "    \"\"\"lib's base = 100.\"\"\"\n"
        "    return 100\n"
        "\n"
        "struct Widget:\n"
        "    id: int\n"
        "    size: int = base()\n";
    static const char *const main_src =
        "\"\"\"A field default resolves in its struct's module, not "
        "here.\"\"\"\n"
        "from velo_xmoddef_lib import Widget\n"
        "\n"
        "task base() -> int:\n"
        "    \"\"\"this module's shadowing base = 999.\"\"\"\n"
        "    return 999\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Widget(1) omits size; its default is lib.base(), so "
        "100.\"\"\"\n"
        "    w: Widget = Widget(1)\n"
        "    return w.size\n";

    /* The sibling module the import resolves to, beside the main in the cwd.
     * Its name is unique to this binary, so `ctest -j` shares no collision. */
    FILE *lib = fopen("velo_xmoddef_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_xmoddef", &loaded, &diag);
    (void)remove("velo_xmoddef_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "struct_field_default_cross_module");
    velo_lang_loaded_free(&loaded);
}
/* A reflected `in` with an impure left operand reads `__contains__`'s
 * parameter in the STRUCT's module: `x: Item` names the lib's Item, which the
 * importer does not import, or shadows with a struct of its own. Both orders
 * must be left first: the log reads 1 then 2 (121 with the result). */
void
test_codegen_reflected_in_cross_module(void)
{
    static const char *const lib_src =
        "\"\"\"Reflected-in fixture.\"\"\"\n"
        "struct Item:\n    n: int\n\n"
        "struct Bag:\n    n: int\n"
        "    def __contains__(self, x: Item) -> bool:\n"
        "        \"\"\"same n.\"\"\"\n"
        "        return x.n == self.n\n\n"
        "task make_item(mut log: List[int], n: int) -> Item:\n"
        "    \"\"\"log 1.\"\"\"\n    log.append(1)\n    return Item(n)\n\n"
        "task make_bag(mut log: List[int], n: int) -> Bag:\n"
        "    \"\"\"log 2.\"\"\"\n    log.append(2)\n    return Bag(n)\n";
    static const char *const mains[] = {
        "\"\"\"The lib's Item is not imported.\"\"\"\n"
        "from velo_xmodin_lib import make_item, make_bag\n\n"
        "task main() -> int:\n"
        "    \"\"\"121.\"\"\"\n"
        "    mut log: List[int] = []\n"
        "    r: bool = make_item(log, 1) in make_bag(log, 1)\n"
        "    return log[0] * 100 + log[1] * 10 + int(r)\n",
        "\"\"\"The importer's own Item shadows the lib's.\"\"\"\n"
        "from velo_xmodin_lib import make_item, make_bag\n\n"
        "struct Item:\n    s: str\n\n"
        "task main() -> int:\n"
        "    \"\"\"121.\"\"\"\n"
        "    mut log: List[int] = []\n"
        "    r: bool = make_item(log, 1) in make_bag(log, 1)\n"
        "    return log[0] * 100 + log[1] * 10 + int(r)\n",
    };
    FILE *lib = fopen("velo_xmodin_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));
    for (size_t i = 0; i < sizeof mains / sizeof *mains; i++) {
        velo_lang_loaded_t loaded = {0};
        velo_lang_eval_diag_t diag = {0};
        velo_error_code_t e =
            velo_case_load_src(mains[i], "codegen_xmodin", &loaded, &diag);
        if (e != VELO_SUCCESS) {
            (void)remove("velo_xmodin_lib.velo");
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
        velo_lang_cell_t v = velo_lang_cell_none();
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
        if (e != VELO_SUCCESS || v.as.i != 121) {
            (void)remove("velo_xmodin_lib.velo");
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
        TEST_ASSERT_EQUAL_INT64(121, v.as.i);
        assert_codegen_prog(loaded.merged, "reflected_in_cross_module");
        velo_lang_loaded_free(&loaded);
    }
    (void)remove("velo_xmodin_lib.velo");
}
/* gitea #399: an imported GENERIC instantiated on a type declared in the
 * caller's (main) module. The clone's body resolves in the GENERIC's module,
 * where the caller's `P` is not a flat name, so the spliced type argument was
 * "unknown type" there. Type-complete fixtures (a struct with a dunder, an
 * enum, a sum type, a generic struct, a nested generic call across a second
 * module), absolute stdout + result, and the same generics at a builtin type
 * still working. */
void
test_codegen_imported_generic_on_main_type(void)
{
    static const char *const b_src =
        "\"\"\"Fixture B: the innermost generic.\"\"\"\n"
        "\n"
        "task pick_min[T](a: T, b: T) -> T:\n"
        "    \"\"\"The smaller of two, by the element type's own "
        "__lt__.\"\"\"\n"
        "    if b < a:\n"
        "        return b\n"
        "    return a\n";
    static const char *const a_src =
        "\"\"\"Fixture A: generics that import another module's "
        "generic.\"\"\"\n"
        "from velo_g399_b import pick_min\n"
        "\n"
        "task smallest[T](xs: List[T]) -> T:\n"
        "    \"\"\"Nested generic call, resolved in this module.\"\"\"\n"
        "    return pick_min(xs[0], xs[1])\n"
        "\n"
        "task first[T](xs: List[T]) -> T:\n"
        "    \"\"\"The head of a list, any element type.\"\"\"\n"
        "    h: @typeof(xs[0]) = xs[0]\n"
        "    return h\n"
        "\n"
        "struct Wrap[T]:\n"
        "    v: T\n"
        "\n"
        "    def get(self) -> T:\n"
        "        \"\"\"The wrapped value.\"\"\"\n"
        "        return self.v\n";
    static const char *const main_src =
        "\"\"\"gitea #399 main: its OWN struct/enum/sum instantiate imported "
        "generics.\"\"\"\n"
        "from sort import sorted\n"
        "from velo_g399_a import smallest, first, Wrap\n"
        "\n"
        "struct P:\n"
        "    a: int\n"
        "    b: int\n"
        "\n"
        "    def __lt__(self, o: P) -> bool:\n"
        "        \"\"\"Order by a.\"\"\"\n"
        "        return self.a < o.a\n"
        "\n"
        "enum Color:\n"
        "    RED\n"
        "    GREEN\n"
        "\n"
        "struct Circle:\n"
        "    r: int\n"
        "\n"
        "struct Square:\n"
        "    s: int\n"
        "\n"
        "type Shape = Circle | Square\n"
        "\n"
        "task area(s: Shape) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match s:\n"
        "        case Circle(r):\n"
        "            return r * 3\n"
        "        case Square(w):\n"
        "            return w * w\n"
        "    return 0\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"m\"\"\"\n"
        "    ps: List[P] = [P(3, 1), P(1, 2), P(3, 0), P(2, 9)]\n"
        "    for p in sorted(ps):\n"
        "        print(p.a, p.b)\n"
        "    m: P = smallest(ps)\n"
        "    print(m.a)\n"
        "    cs: List[Color] = [Color.GREEN, Color.RED]\n"
        "    c: Color = first(cs)\n"
        "    print(c == Color.GREEN)\n"
        "    ss: List[Shape] = [Square(4), Circle(2)]\n"
        "    h: Shape = first(ss)\n"
        "    print(area(h))\n"
        "    w: Wrap[P] = Wrap(P(7, 7))\n"
        "    print(w.get().a)\n"
        "    xs: List[int] = [3, 1]\n"
        "    print(smallest(xs))\n"
        "    return m.a + w.get().a\n";

    const char *const mods[2][2] = {{"velo_g399_b.velo", b_src},
                                    {"velo_g399_a.velo", a_src}};
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(mods[i][0], "wb");
        TEST_ASSERT_NOT_NULL(f);
        size_t n = strlen(mods[i][1]);
        TEST_ASSERT_EQUAL_size_t(n, fwrite(mods[i][1], 1, n, f));
        TEST_ASSERT_EQUAL_INT(0, fclose(f));
    }

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_g399", &loaded, &diag);
    (void)remove("velo_g399_b.velo");
    (void)remove("velo_g399_a.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    g_cg_expect_out = "1 2\n2 9\n3 1\n3 0\n1\nTrue\n16\n7\n1\n";
    g_cg_expect_set = true;
    g_cg_expect = 8;
    assert_codegen_prog(loaded.merged, "imported_generic_on_main_type");
    velo_lang_loaded_free(&loaded);
}
/* A MODULE-FUNCTION value (`m.f`) used as a value-task in an otherwise-async
 * program lowers + runs identically to the VM. This is the SECOND value-task
 * registration path (module_value_task_decl) — the single-file assert_codegen
 * harness structurally cannot reach it, so the inline/parity value-task cases
 * only cover the bare-IDENT path; this loader-driven case pins the module path
 * so it does not regress silently. */
void
test_codegen_valuetask_module_in_async(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module value-task fixture.\"\"\"\n"
        "task quad(x: int) -> int:\n"
        "    \"\"\"lib's quad = x * 4.\"\"\"\n"
        "    return x * 4\n";
    static const char *const main_src =
        "\"\"\"A module function used as a first-class value in an async "
        "program.\"\"\"\nimport time\n"
        "from velo_vtmod_lib import quad\n"
        "\n"
        "task apply(f: (int) -> int, n: int) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return f(n)\n"
        "\n"
        "task worker() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    time.sleep(1)\n"
        "    return 5\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Hold the imported quad as a value across a Domain park, "
        "then "
        "also pass it to a sync helper. 5 + apply(quad, 10)=40 + "
        "held(2)=8 = 53.\"\"\"\n"
        "    held: (int) -> int = quad\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn worker() inside d\n"
        "        v: int = await h\n"
        "        r = v\n"
        "    return r + apply(quad, 10) + held(2)\n";

    /* The sibling module the import resolves to, beside the main in the cwd.
     * Its name is unique to this binary, so `ctest -j` shares no collision. */
    FILE *lib = fopen("velo_vtmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_vtmod", &loaded, &diag);
    (void)remove("velo_vtmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "valuetask_module_in_async");
    velo_lang_loaded_free(&loaded);
}
void
test_codegen_native_write_file_roundtrip(void)
{
    assert_codegen("native_write_file_roundtrip");
}
void
test_codegen_native_write_faulting_arg_does_not_crash(void)
{
    assert_codegen("native_write_faulting_arg_does_not_crash");
}
void
test_codegen_native_close_faulting_arg_does_not_crash(void)
{
    assert_codegen("native_close_faulting_arg_does_not_crash");
}
void
test_codegen_native_open_faulting_arg_does_not_crash(void)
{
    assert_codegen("native_open_faulting_arg_does_not_crash");
}
void
test_codegen_native_print_file_containers(void)
{
    assert_codegen("native_print_file_containers");
}
void
test_codegen_native_read_stdin_lines(void)
{
    assert_codegen("native_read_stdin_lines");
}
void
test_codegen_native_print_scalars(void)
{
    assert_codegen("native_print_scalars");
}
void
test_codegen_native_print_loop(void)
{
    assert_codegen("native_print_loop");
}
void
test_codegen_native_print_containers(void)
{
    assert_codegen("native_print_containers");
}
void
test_codegen_native_print_nested_struct(void)
{
    assert_codegen("native_print_nested_struct");
}
void
test_codegen_native_print_null_struct(void)
{
    /* Printing a struct-typed value that is None (a field read and a direct
     * local): the VM oracle's type-directed renderer dispatches on the STRUCT
     * static kind, so it must detect the None (NULL object pointer) rather than
     * deref it. */
    assert_codegen("native_print_null_struct");
}
void
test_codegen_native_str_struct(void)
{
    assert_codegen("native_str_struct");
}
void
test_codegen_native_list_of_structs(void)
{
    assert_codegen("native_list_of_structs");
}
void
test_codegen_native_nested_list(void)
{
    assert_codegen("native_nested_list");
}
void
test_codegen_native_dict_of_lists(void)
{
    assert_codegen("native_dict_of_lists");
}
void
test_codegen_native_list_of_bools_and_enums(void)
{
    assert_codegen("native_list_of_bools_and_enums");
}
void
test_codegen_native_list_of_strings(void)
{
    assert_codegen("native_list_of_strings");
}
void
test_codegen_native_list_float(void)
{
    assert_codegen("native_list_float");
}
void
test_codegen_native_list_float_iter(void)
{
    assert_codegen("native_list_float_iter");
}
void
test_codegen_native_list_float_widen(void)
{
    assert_codegen("native_list_float_widen");
}
void
test_codegen_native_list_float_mutate(void)
{
    assert_codegen("native_list_float_mutate");
}
void
test_codegen_native_dict_ii_float(void)
{
    assert_codegen("native_dict_ii_float");
}
void
test_codegen_native_dict_si_float(void)
{
    assert_codegen("native_dict_si_float");
}
void
test_codegen_native_dict_si_float_mutate(void)
{
    assert_codegen("native_dict_si_float_mutate");
}
void
test_codegen_native_list_float_comp(void)
{
    assert_codegen("native_list_float_comp");
}
void
test_codegen_native_dict_ii_float_comp(void)
{
    assert_codegen("native_dict_ii_float_comp");
}
void
test_codegen_native_void_helper(void)
{
    assert_codegen("native_void_helper");
}
void
test_codegen_native_void_main(void)
{
    assert_codegen("native_void_main");
}
/* THE ASYNC TWIN, and the reason it is its own row rather than a line in the
 * one above: it goes through a DIFFERENT emitter (codegen_async.c's
 * emit_native_async_run), whose task struct has its own five-way member
 * disjunction. A void, non-fallible async entry with no locals satisfies none
 * of them, so the container-of recovery is dead and `-Wunused-variable` is
 * fatal here now that this harness reads tools/codegen_parity.cflags. Nothing
 * else in the 850 cases or the 168 examples has this shape. */
void
test_codegen_native_async_void_entry(void)
{
    assert_codegen("native_async_void_entry");
}
void
test_codegen_native_generic_task_identity(void)
{
    assert_codegen("native_generic_task_identity");
}
void
test_codegen_native_generic_task_container(void)
{
    assert_codegen("native_generic_task_container");
}
void
test_codegen_native_generic_task_multi(void)
{
    assert_codegen("native_generic_task_multi");
}
void
test_codegen_native_generic_task_multi_struct(void)
{
    assert_codegen("native_generic_task_multi_struct");
}
void
test_codegen_native_generic_task_multi_container(void)
{
    assert_codegen("native_generic_task_multi_container");
}
/* gitea #670: a generic's int parameter DEFAULT into `T` is widened per
 * instantiation -- the float clone's I2F used to ride the shared generic
 * node into the int clone (VM printed the float's bits), in both orders;
 * and its twin, an empty `{}` default's Set rewrite refusing the Dict
 * instantiation. */
void
test_codegen_native_generic_default_widen_per_instantiation(void)
{
    assert_codegen_out("native_generic_default_widen_per_instantiation",
                       "1.5 4 9 0.25\n6 0.75\n");
    assert_codegen_out("native_generic_default_empty_set_per_instantiation",
                       "1 2\n2 1\n");
}
void
test_codegen_native_generic_struct(void)
{
    assert_codegen("native_generic_struct");
}
void
test_codegen_native_generic_struct_of_struct(void)
{
    assert_codegen("native_generic_struct_of_struct");
}
void
test_codegen_native_generic_struct_multi(void)
{
    assert_codegen("native_generic_struct_multi");
}
void
test_codegen_native_generic_struct_multi_two_params(void)
{
    assert_codegen("native_generic_struct_multi_two_params");
}
void
test_codegen_native_generic_struct_multi_render(void)
{
    assert_codegen("native_generic_struct_multi_render");
}
void
test_codegen_native_generic_struct_methods_multi(void)
{
    /* A generic struct WITH methods at two instantiations: the front end
     * clones it per instantiation, so codegen emits a plain concrete struct
     * (velo_user_Box__int / velo_user_Box__str) and NATIVE methods for each —
     * with no generic-struct machinery involved. */
    assert_codegen("native_generic_struct_methods_multi");
}
void
test_codegen_native_generic_struct_kinds(void)
{
    /* A methodful generic struct at every natively-lowered argument kind —
     * including an ENUM argument, whose typed zero used to dereference a NULL
     * decl (expr_struct is struct-only; the fix reads the nominal decl off the
     * access node's rtype). */
    assert_codegen("native_generic_struct_kinds");
}
void
test_codegen_native_fieldless_struct(void)
{
    /* A field-less struct is legal — a doc-only UNIT type (the payload-free
     * variant of a sum type) or a methods-only stateless value. It lowered to
     * `struct velo_user_X {};`: not ISO C, and — the reason this case runs
     * rather than merely type-checks — SIZE ZERO, so the arena returned the
     * SAME pointer for two constructions. Two distinct values aliased, and
     * struct `==` (reference equality) answered true natively where the VM
     * answers false. The emitted placeholder member buys the identity back. */
    assert_codegen("native_fieldless_struct");
}
void
test_codegen_native_protocol_dispatch(void)
{
    assert_codegen("native_protocol_dispatch");
}
void
test_codegen_native_protocol_method_arg(void)
{
    assert_codegen("native_protocol_method_arg");
}
void
test_codegen_native_method_protocol_param(void)
{
    assert_codegen("native_method_protocol_param");
}
void
test_codegen_native_struct_method(void)
{
    assert_codegen("native_struct_method");
}
void
test_codegen_native_struct_method_mutate(void)
{
    assert_codegen("native_struct_method_mutate");
}
void
test_codegen_native_struct_method_calls_method(void)
{
    assert_codegen("native_struct_method_calls_method");
}
void
test_codegen_native_list_comprehension(void)
{
    assert_codegen("native_list_comprehension");
}
void
test_codegen_native_comprehension_var_scoped(void)
{
    assert_codegen_value("native_comprehension_var_scoped", 115);
}
void
test_codegen_native_set_comprehension(void)
{
    assert_codegen("native_set_comprehension");
}
void
test_codegen_native_dict_comprehension(void)
{
    assert_codegen("native_dict_comprehension");
}
void
test_codegen_native_nullable_struct_list(void)
{
    assert_codegen("native_nullable_struct_list");
}
void
test_codegen_native_field_of_none_faults(void)
{
    assert_codegen("native_field_of_none_faults");
}
void
test_codegen_native_list_len(void)
{
    assert_codegen("native_list_len");
}
void
test_codegen_native_list_index(void)
{
    assert_codegen("native_list_index");
}
void
test_codegen_native_list_index_oob_faults(void)
{
    assert_codegen("native_list_index_oob_faults");
}
void
test_codegen_native_print_faulting_arg_writes_nothing(void)
{
    assert_codegen("native_print_faulting_arg_writes_nothing");
}
void
test_codegen_native_print_faulting_middle_arg_writes_nothing(void)
{
    assert_codegen("native_print_faulting_middle_arg_writes_nothing");
}
void
test_codegen_native_print_faulting_call_arg_writes_nothing(void)
{
    assert_codegen("native_print_faulting_call_arg_writes_nothing");
}
void
test_codegen_native_print_faulting_arg_in_domain_writes_nothing(void)
{
    assert_codegen("native_print_faulting_arg_in_domain_writes_nothing");
}
#if !defined(_WIN32)
/* These three pin a native==VM runtime fault on a FAILED file I/O — a failed
 * write (/dev/full: open succeeds, every write ENOSPC), a failed print(file=)
 * sink write, and a failed read (a directory read, EISDIR). They are
 * LINUX-guarded because /dev/full and directory-read-faults are POSIX-only:
 * Windows has no /dev/full, so the case would not fault there. */
void
test_codegen_native_write_dev_full_faults(void)
{
    assert_codegen("native_write_dev_full_faults");
}
void
test_codegen_native_print_file_dev_full_faults(void)
{
    assert_codegen("native_print_file_dev_full_faults");
}
void
test_codegen_native_read_dir_faults(void)
{
    assert_codegen("native_read_dir_faults");
}
#endif
void
test_codegen_native_list_for_sum(void)
{
    assert_codegen("native_list_for_sum");
}
void
test_codegen_native_unannotated_call(void)
{
    assert_codegen("native_unannotated_call");
}
void
test_codegen_native_unannotated_recursion(void)
{
    assert_codegen("native_unannotated_recursion");
}
void
test_codegen_native_unannotated_list_return(void)
{
    assert_codegen("native_unannotated_list_return");
}
void
test_codegen_native_power(void)
{
    assert_codegen("native_power");
}
void
test_codegen_native_float_pow(void)
{
    assert_codegen("native_float_pow");
}
void
test_codegen_native_float_floordiv(void)
{
    assert_codegen("native_float_floordiv");
}
void
test_codegen_native_float_floordiv_zero_faults(void)
{
    assert_codegen("native_float_floordiv_zero_faults");
}
void
test_codegen_native_float_mul_add_unfused(void)
{
    assert_codegen("native_float_mul_add_unfused");
}
void
test_codegen_native_empty_list(void)
{
    assert_codegen("native_empty_list");
}
/* A mixed/unjoinable list literal infers TY_ANY (a boxed residue the
 * interpreters still run); the native-only C backend can no longer fall back to
 * boxing, so it rejects the program cleanly instead of miscompiling it. */
void
test_codegen_mixed_list_rejected(void)
{
    char *src = velo_case("codegen", "mixed_list_no_common_type");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    /* A mixed-element list literal ([1, "hi"]) has no common element type: it
     * is now rejected by EVERY backend (the interpreters run the recording
     * checker too), not just the C backend — the language admits no List[any].
     */
    velo_scheduler_reset_ids();
    velo_lang_cell_t ov = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_run_vm(prog, "main", &ov, NULL, NULL));

    /* The C backend rejects it too (unchanged). */
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, crc);

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}
void
test_codegen_native_power_neg_exp_faults(void)
{
    assert_codegen("native_power_neg_exp_faults");
}
void
test_codegen_native_bitwise(void)
{
    assert_codegen("native_bitwise");
}
void
test_codegen_native_bitwise_bool(void)
{
    assert_codegen("native_bitwise_bool");
}
void
test_codegen_native_floordiv_bool_zero_faults(void)
{
    assert_codegen("native_floordiv_bool_zero_faults");
}
void
test_codegen_native_index_by_bool(void)
{
    assert_codegen("native_index_by_bool");
}
void
test_codegen_native_shifts(void)
{
    assert_codegen("native_shifts");
}
void
test_codegen_native_shift_out_of_range_faults(void)
{
    assert_codegen("native_shift_out_of_range_faults");
}
/* Slice 1 of the native async runtime: a suspending child task (`sleep`), a
 * messaging-tier `main` opening a Domain (velo_nursery), `spawn`, and the
 * drain-park join. Runs the generated state machines on the engine harness. */
void
test_codegen_native_concurrency(void)
{
    assert_codegen("native_concurrency");
}
void
test_codegen_native_void_spawn(void)
{
    assert_codegen("native_void_spawn");
}
/* Fault propagation for structured concurrency (DEC-FP-*): a spawned child that
 * faults with no explicit await now faults the parent at the Domain drain-join,
 * identically on both backends. Each of these FAULTS (the harness's "E" marker
 * + non-zero child exit); the last locks the DEC-FP-6 invariant that an
 * un-awaited typed `fail` stays a VALUE and does NOT manufacture a scope fault.
 */
void
test_codegen_fault_bare_spawn_propagates(void)
{
    assert_codegen("fault_bare_spawn_propagates");
}
void
test_codegen_fault_parallel_for_body_propagates(void)
{
    assert_codegen("fault_parallel_for_body_propagates");
}
void
test_codegen_fault_escape_edge_wins(void)
{
    assert_codegen("fault_escape_edge_wins");
}
void
test_codegen_fault_nested_domain_propagates(void)
{
    assert_codegen("fault_nested_domain_propagates");
}
void
test_codegen_fault_unawaited_typed_fail_stays_value(void)
{
    assert_codegen("fault_unawaited_typed_fail_stays_value");
}
/* Gitea #134 CF-S2: `with Domain(isolate=True) as d:` — a contained child
 * fault is counted, never propagated. See docs/contained-fault-design.md.
 */
void
test_codegen_native_contained_fault_siblings_complete(void)
{
    /* pin (a): absolute value (both backends agree it's 14) plus the
     * differential (VM vs native). */
    assert_codegen_value("native_contained_fault_siblings_complete", 14);
    /* pin (b): the faulted child's CRITICAL line appears EXACTLY once on
     * stderr, on both backends — never swallowed, never doubled. */
    assert_codegen_stderr_count("native_contained_fault_siblings_complete", 1);
    /* gitea #590: the contained fault also logs ONE visible WARNING on both
     * backends (nothing else reports it); a joined, uncontained fault logs
     * none (its join raises). */
    assert_codegen_contained_warning_count(
        "native_contained_fault_siblings_complete", 1);
    assert_codegen_contained_warning_count("join_names_child", 0);
}
void
test_codegen_native_contained_fault_awaited_raises(void)
{
    /* pin (c), DEC-CF-3: an explicit await of the faulted child still
     * raises "awaited task failed" — containment never hides an EXPLICIT
     * observation, only the implicit scope-level one. */
    assert_codegen("native_contained_fault_awaited_raises");
    assert_case_vm_fails("native_contained_fault_awaited_raises");
}
void
test_codegen_native_contained_fault_nested_plain_inner(void)
{
    /* pin (d), nesting #1: a contained child that itself opens a PLAIN
     * inner Domain whose own grandchild faults — the child's OWN fault
     * (from its non-isolated inner scope) is what the outer isolated
     * scope contains. */
    assert_codegen_value("native_contained_fault_nested_plain_inner", 15);
}
void
test_codegen_native_contained_fault_nested_isolated_inner(void)
{
    /* pin (d), nesting #2: an isolated inner Domain owned by a child of a
     * PLAIN outer scope — the inner fault never even reaches the outer,
     * which never latches (nothing to nest, from the outer's view). */
    assert_codegen_value("native_contained_fault_nested_isolated_inner", 10);
}
void
test_codegen_native_domain_cancel_isolated(void)
{
    /* pin (e): an explicit `d.cancel()` on an isolated scope still cancels
     * every outstanding child, unaffected by containment. */
    assert_codegen_value("native_domain_cancel_isolated", 7);
}
void
test_codegen_native_domain_deadline_cancels_isolated(void)
{
    /* pin (e), plus the combined grammar form `Domain(<deadline>,
     * isolate=True)`: a scope deadline still cancels on expiry, and
     * expiry is not itself a fault. */
    assert_codegen_value("native_domain_deadline_cancels_isolated", 7);
}
void
test_codegen_native_contained_fault_socket_closed_once(void)
{
    /* pin (f): a moved socket is closed exactly once by a contained
     * child's own teardown — the accept loop and its listener survive a
     * contained handler fault to serve a later connection normally. */
    assert_codegen_value("native_contained_fault_socket_closed_once", 3);
}
/* The two family-joint cases (mangle.h). Both are parity cases rather than
 * unit tests because the property they pin is about the EMITTED NAMES: a
 * unit test on the joints themselves (test_lang_lexer) can prove they hold the
 * reserved run and differ from each other, but only compiling the C proves two
 * families never minted the same symbol. */
void
test_codegen_generic_joint_vs_type_named_generic(void)
{
    assert_codegen("generic_joint_vs_type_named_generic");
}
/* The generic NESTING joint (typecheck_decl.c mangle_type): idty[Box[int]] and
 * idty[Box_int] (and the List/Tuple/Func twins) are distinct clones. PLANT:
 * nest_joint back to a single `_` -> "two instantiations that specialize to
 * the same name". */
void
test_codegen_generic_nesting_joint_not_forgeable(void)
{
    assert_codegen_out("generic_nesting_joint_not_forgeable", "7654322\n");
}
/* The C backend's specialization tokens (codegen_types.c mangle_token and
 * mangle_ctype_walk) are reserved type names. PLANT: CT_FLOAT back to "flt"
 * -> "conflicting types for velo_new_Box___G___flt"; mangle_put "fn" without
 * the count joint -> conflicting velo_new_Box___G___fn1___G___int___G___int. */
void
test_codegen_mangle_tokens_not_forgeable(void)
{
    assert_codegen_out("codegen_mangle_tokens_not_forgeable",
                       "6112\n1.5\n4\n102\n");
}
void
test_codegen_for_temp_names_survive_a_long_base(void)
{
    assert_codegen("for_temp_names_survive_a_long_base");
}
void
test_codegen_nested_generic_specializations_stay_distinct(void)
{
    assert_codegen("nested_generic_specializations_stay_distinct");
}
void
test_codegen_builtin_element_types_share_one_specialization(void)
{
    assert_codegen("builtin_element_types_share_one_specialization");
}
void
test_codegen_generic_struct_field_over_typevar(void)
{
    assert_codegen("generic_struct_field_over_typevar");
}
void
test_codegen_generic_struct_field_nested_twice(void)
{
    assert_codegen("generic_struct_field_nested_twice");
}
void
test_codegen_generic_struct_self_referential(void)
{
    assert_codegen("generic_struct_self_referential");
}
void
test_codegen_protocol_dispatch_by_signature_not_name(void)
{
    assert_codegen("protocol_dispatch_by_signature_not_name");
}
/* A `@derive[iter]` traversal must lower natively and agree with the VM — both
 * the visit ORDER (printed, so the whole sequence is diffed, not just a sum)
 * and the two edge shapes (a nullable self-reference, and a `list[Self]`). */
void
test_codegen_derive_iter(void)
{
    assert_codegen("native_derive_iter");
}
/* Both edge KINDS on ONE struct, with a None element inside the list edge —
 * where the slot-reuse branch, the per-list cursor, and the None guard
 * interact. The single-edge-kind case above cannot reach that combination. */
void
test_codegen_derive_iter_mixed_edges(void)
{
    assert_codegen("native_derive_iter_mixed_edges");
}
/* The GRAPH orders: a DAG visited once and a CYCLE that terminates, both
 * lowered natively. This is the case that pins `id()` + `set[int]` agreeing
 * across the two backends — the whole cycle-safety mechanism. */
void
test_codegen_derive_iter_graph(void)
{
    assert_codegen("native_derive_iter_graph");
}
/* `id()` itself: the VM reads a struct pointer, the C backend casts one. The
 * VALUE differs per run, so the case compares only its relations. */
void
test_codegen_id_builtin(void)
{
    assert_codegen("native_id_builtin");
}
/* The BFS walk: a queue with a read cursor rather than the stack DFS uses, so
 * it exercises a different push shape (append-only, no slot reuse). The visit
 * ORDER is printed, so a depth-first regression is caught rather than merely a
 * different total. */
void
test_codegen_derive_iter_bfs(void)
{
    assert_codegen("native_derive_iter_bfs");
}
/* `@edges` changes WHICH pushes are emitted, so it has to reach the C backend
 * identically or the two disagree about which nodes the walk even contains —
 * including the upward case, where naming only a back-pointer is the whole
 * traversal. */
void
test_codegen_edges_selection(void)
{
    assert_codegen("native_edges_selection");
}
/* Slice 2 (futures + await, examples/dataflow.velo) is covered by the system
 * codegen-parity test rather than here: this harness's oracle is the
 * VM (velo_lang_run_vm), which drives Domain + spawn + join but not
 * `await` in-process (it parks on a future — engine-only); the system runner's
 * oracle is the VM binary (velo --quiet), which does. */

/* Backlog #31 name allocation: a velo name re-bound at an incompatible C
 * type gets a second C variable (`x___R___2`) and every use resolves to the
 * path-current allocation — these shapes used to DECLINE natively (and the
 * loop-var one bit derive_iter three times). Each case compiles and RUNS the
 * generated C against the VM oracle. */
static void
test_codegen_rebind_linear(void)
{
    assert_codegen("rebind_linear");
}

static void
test_codegen_rebind_loopvar(void)
{
    assert_codegen("rebind_loopvar");
}

static void
test_codegen_rebind_branch_local(void)
{
    assert_codegen("rebind_branch_local");
}

static void
test_codegen_rebind_param(void)
{
    assert_codegen("rebind_param");
}

static void
test_codegen_rebind_self_ref(void)
{
    assert_codegen("rebind_self_ref");
}

static void
test_codegen_rebind_sum_scalar(void)
{
    assert_codegen("rebind_sum_scalar");
}

static void
test_codegen_rebind_loop_no_top_use(void)
{
    assert_codegen("rebind_loop_no_top_use");
}

/* Gitea #287: a match-arm CAPTURE that reuses a live local's name at another
 * type — the nine capture store sites now route through cg_alloc_bind
 * (lower_match_capture_target) exactly like a rebind_* case's LET/ASSIGN,
 * instead of declining via local_sync_alloc_unsupported. Compile+run vs the
 * VM oracle, like the rebind_* cases above. */
static void
test_codegen_match_capture_shadow_param(void)
{
    assert_codegen("match_capture_shadow_param");
}

static void
test_codegen_match_capture_shadow_method(void)
{
    assert_codegen("match_capture_shadow_method");
}

static void
test_codegen_match_capture_shadow_nested(void)
{
    assert_codegen("match_capture_shadow_nested");
}

static void
test_codegen_match_capture_shadow_loop(void)
{
    assert_codegen("match_capture_shadow_loop");
}

static void
test_codegen_match_capture_outer_read_after(void)
{
    assert_codegen("match_capture_outer_read_after");
}

static void
test_codegen_match_capture_same_type(void)
{
    assert_codegen("match_capture_same_type");
}

/* gitea #287 review Blocker: lower_native_match's final entry-fold used to
 * run unconditionally, unlike typecheck.c's check_stmt MATCH case (which
 * skips it for a provably TOTAL match). #287's own gate-widening made this
 * reachable through a capture for the first time — a single, trivially-total
 * catch-all capture arm that shadows an outer local, read again after the
 * match, resolved to the stale pre-match C variable and emitted uncompilable
 * C. Fixed by sharing one totality predicate (velo_ast_match_is_total,
 * ast.c) between the checker and codegen.c instead of two that could drift.
 * Both cases compile, run, and diff against the VM oracle. */
static void
test_codegen_match_capture_total_single_arm_rebind(void)
{
    assert_codegen_value("match_capture_total_single_arm_rebind", 5);
}

static void
test_codegen_match_capture_total_wildcard_then_rebind(void)
{
    assert_codegen_value("match_capture_total_wildcard_then_rebind", 3);
}

/* gitea #290 item 1 (a #287 follow-up): codegen_async.c lowered a park-
 * bearing match's captures through its own bare-cx_ident scheme, still
 * gated by the async engine's one-declaration-per-name model, so a capture
 * shadowing a live local at another type INSIDE AN ASYNC TASK still
 * declined even after #287 fixed the sync side. Fixed by giving a capture
 * its own persisted struct member (since gitea #782 the frame-wide
 * cg_frame_collect_idents / cg_frame_ordinal / cg_frame_member_spelling,
 * codegen_types_frame.c, one member per identity for every binding kind)
 * — the async twin of #287's cg_alloc_bind routing, mirroring the SAME six
 * shapes #287 pinned, each now moved inside a task that PARKS (a `sleep` in
 * the capturing arm) so the match lowers through emit_async_match's goto
 * machine instead of the sync lower_native_match. Compile+run vs the VM
 * oracle, like the sync originals. */
static void
test_codegen_match_capture_async_shadow_param(void)
{
    assert_codegen("match_capture_async_shadow_param");
}

static void
test_codegen_match_capture_async_shadow_domain(void)
{
    assert_codegen("match_capture_async_shadow_domain");
}

static void
test_codegen_match_capture_async_shadow_loop(void)
{
    assert_codegen("match_capture_async_shadow_loop");
}

static void
test_codegen_match_capture_async_shadow_nested(void)
{
    assert_codegen("match_capture_async_shadow_nested");
}

static void
test_codegen_match_capture_async_outer_read_after(void)
{
    assert_codegen("match_capture_async_outer_read_after");
}

static void
test_codegen_match_capture_async_same_type(void)
{
    assert_codegen("match_capture_async_same_type");
}

/* gitea #290 item 2 (a #287 review follow-up): lower_native_match's running
 * per-arm C-variable fold used to merge EVERY arm's exit state into the
 * accumulator unconditionally, including a DIVERGING arm's (return/fail/
 * break) — unlike typecheck.c's sym_merge, which never folds a diverting
 * arm's own exit into the checker's live-arm accumulator (gitea #272's
 * stmt_diverts). Before this fix a diverging arm sitting between two LIVE
 * arms that agree on a rebind could fall the running merge back to the
 * STALE pre-match allocation via cg_alloc_merge's mismatch fallback, even
 * though the checker's live-arm-only fold accepts the post-match read at
 * the NEW type — confirmed with tools/parity.sh: exit 4 (generated C did
 * not compile, `(p)->velo__len` against an `int64_t p`) on the unfixed
 * build. Fixed by sharing the checker's own diverts predicate
 * (velo_ast_stmt_diverts/velo_ast_block_diverts/velo_ast_match_diverts,
 * moved to ast.c) and excluding a diverting arm from the fold in codegen.c
 * the same way. c = BLUE takes the third (live) arm, exercising the actual
 * merged value (len("blue") == 4), not just that it compiles. */
static void
test_codegen_match_diverting_arm_rebind_excluded_from_fold(void)
{
    assert_codegen_value("match_diverting_arm_rebind_excluded_from_fold", 4);
}

/* Backlog #29 S4 follow-on content: xs.pop() and s.remove(x) — the list can
 * finally SHRINK (the gap #31's self-hosting notes flagged). Compile+run vs
 * the VM oracle. */
static void
test_codegen_list_pop_methods(void)
{
    assert_codegen("list_pop_methods");
}

static void
test_codegen_set_remove_methods(void)
{
    assert_codegen("set_remove_methods");
}

static void
test_codegen_list_pop_empty_faults(void)
{
    assert_codegen("list_pop_empty_faults");
}

static void
test_codegen_void_helper_entry_guard(void)
{
    assert_codegen("void_helper_entry_guard");
}

static void
test_codegen_token_list_roundtrip(void)
{
    assert_codegen("token_list_roundtrip");
}

static void
test_codegen_read_whole_file(void)
{
    assert_codegen("read_whole_file");
}

static void
test_codegen_read_stdin_eof(void)
{
    assert_codegen("read_stdin_eof");
}

static void
test_codegen_void_method_call(void)
{
    assert_codegen("void_method_call");
}

static void
test_codegen_multiline_literals(void)
{
    assert_codegen("multiline_literals");
}

static void
test_codegen_trailing_commas(void)
{
    assert_codegen("trailing_commas");
}

/* gitea #1680: a const named like a builtin, read; a nearer local called. */
static void
test_codegen_const_named_like_builtin(void)
{
    assert_codegen("const_named_like_builtin");
}

static void
test_codegen_const_aggregates(void)
{
    assert_codegen("const_aggregates");
}

static void
test_codegen_match_on_strings(void)
{
    assert_codegen("match_on_strings");
}

static void
test_codegen_readline_keeps_newline_native(void)
{
    assert_codegen_value("readline_keeps_newline_native", 304);
}

static void
test_codegen_readline_native(void)
{
    assert_codegen("readline_native");
}

static void
test_codegen_iter_file_lines_native(void)
{
    assert_codegen("iter_file_lines_native");
    assert_case_vm_int("iter_file_lines_native", 3);
    /* Temp file written into the CWD by the .velo program itself (gitea
     * #149; the language has no file-delete builtin). */
    (void)remove("iter_file_lines_native.tmp");
}

static void
test_codegen_iter_file_crlf_native(void)
{
    assert_codegen("iter_file_crlf_native");
    assert_case_vm_int("iter_file_crlf_native", 3);
    (void)remove("iter_file_crlf_native.tmp");
}

static void
test_codegen_iter_file_blank_line_native(void)
{
    assert_codegen("iter_file_blank_line_native");
    /* Two lines ("alpha", then the genuinely blank one) — NOT one, which is
     * exactly what a `line == ""` sentinel would (wrongly) report by
     * mistaking the blank line for EOF. */
    assert_case_vm_int("iter_file_blank_line_native", 2);
    (void)remove("iter_file_blank_line_native.tmp");
}

#if defined(__linux__)
static void
test_codegen_iter_file_read_error_faults_native(void)
{
    assert_codegen("iter_file_read_error_faults_native");
    /* The absolute half assert_codegen cannot give: a fault swallowed
     * IDENTICALLY on both backends (e.g. the loop's error check dropped)
     * would still diff clean — planted and confirmed in review. */
    assert_case_vm_fails("iter_file_read_error_faults_native");
}
#endif

static void
test_codegen_generator_tasks(void)
{
    assert_codegen("generator_tasks");
}

static void
test_codegen_derive_enum_name(void)
{
    assert_codegen("derive_enum_name");
}

static void
test_codegen_call_result_struct_rewinds_per_pass(void)
{
    assert_codegen("call_result_struct_rewinds_per_pass");
}

static void
test_codegen_str_repeat_aug_assign(void)
{
    assert_codegen("str_repeat_aug_assign");
}

static void
test_codegen_enum_of_plain(void)
{
    assert_codegen("enum_of_plain");
}

static void
test_codegen_enum_of_flags(void)
{
    assert_codegen_value("enum_of_flags", 260409318);
}

/* `<Enum>.all()`: a `@flags` enum's every member (an absolute value: both
 * backends lower the one minted task), a module's enum too, and a method
 * named `all` keeps its meaning. */
static void
test_codegen_enum_all_flags(void)
{
    assert_codegen_value("enum_all_flags", 517);
    assert_codegen_loaded_out("enum_all_module_enum", "63 True\n");
    assert_codegen_value("enum_all_method_named_all", 40);
}

static void
test_codegen_enum_grouped_members(void)
{
    assert_codegen("enum_grouped_members");
}

static void
test_codegen_enum_int_value(void)
{
    assert_codegen("enum_int_value");
}

static void
test_codegen_enum_print_value(void)
{
    assert_codegen("enum_print_value");
}

/* gitea #437: a hand-written enum `__str__` (and a @derive[name] enum) is what
 * print()/str()/f-string render; a plain enum still prints its integer. The
 * absolute text is pinned, not just VM/native agreement -- before the fix
 * print gave the integers and str() was a compile error on both backends. */
static void
test_codegen_enum_str_hand_written(void)
{
    assert_codegen_out("enum_str_hand_written", "red!\n"
                                                "green!\n"
                                                "green!\n"
                                                "green!/red!\n"
                                                "x SOUTH 7\n"
                                                "Plain.B\n");
}

/* gitea #442: a synthesised builtin call (f-string str/format, print()'s
 * str(enum) wrap, @derive[str]'s per-field str, a rewritten method, `with`'s
 * close) is PINNED to the builtin -- a user local / parameter / task of the
 * same name must not capture it. Absolute text, not just VM/native agreement:
 * before the fix both backends failed to compile ("'str' is not a function")
 * or, for the task shadow, rendered through the user's task. */
static void
test_codegen_builtin_pin_local_names(void)
{
    assert_codegen_out("builtin_pin_local_names",
                       "5 6 7\n2.5\n3/4/1.5\ngreen!\ngreen!\nP(1, x)\n"
                       "P(1, x)\n[\"a\", \"b\"]\n");
}

static void
test_codegen_builtin_pin_task_names(void)
{
    assert_codegen_out("builtin_pin_task_names",
                       "101\n7 2.5 102\nred!\ngreen!\nP(1, x)\nP(1, x)\n"
                       "True\nTrue\n10\n");
}

static void
test_codegen_builtin_pin_macro_fstring(void)
{
    assert_codegen_out("builtin_pin_macro_fstring", "n=1\n");
}

/* gitea #441: an enum with a string form (hand-written `__str__`,
 * `@derive[name]`) renders by it NESTED in a printed container or a
 * `@derive[str]` struct field, on both backends; a PLAIN enum renders its
 * default text, `Plain.A` (gitea #1277). The absolute text is pinned, not just
 * VM/native agreement -- before the fix every nested enum printed as its
 * integer and an enum field in a
 * `@derive[str]` struct was a compile error. */
static void
test_codegen_enum_str_in_containers(void)
{
    assert_codegen_out("enum_str_in_containers",
                       "[red!, green!]\n"
                       "[NORTH, SOUTH]\n"
                       "[Plain.A, Plain.B]\n"
                       "{green!}\n"
                       "{SOUTH}\n"
                       "{Plain.B}\n"
                       "{NORTH: red!, SOUTH: green!}\n"
                       "{Plain.A: Plain.B}\n"
                       "{NORTH: Plain.B}\n"
                       "[red!, SOUTH, Plain.B, 7, \"s\"]\n"
                       "[[green!, NORTH]]\n"
                       "{\"k\": [SOUTH]}\n"
                       "P(green!, NORTH, Plain.B, 3)\n"
                       "[P(red!, SOUTH, Plain.A, 4)]\n"
                       "P(red!, SOUTH, Plain.A, 5)\n"
                       "x [red!] SOUTH\n");
    /* print(file=) installs the same hooks at its own site. */
    assert_codegen_out("enum_str_in_containers_file", "14\n");
    /* A user task named `int` never reaches the derived __str__. */
    assert_codegen_out("enum_str_int_pin", "P(Plain.B, 3)\nP(Plain.A, 4)\n");
    /* A faulting nested `__str__`: blamed at the dunder's statement, and the
     * print writes nothing (#439), on both backends. */
    assert_fault_position("fault_position_dunder_print_enum_container",
                          "return f\"{10 // int(self)}\"");
}

/* ENUM-MATCH TOTALITY (L4): a non-@flags enum match whose arms' plain member
 * patterns cover every member is definite-return TOTAL with no `case _:` —
 * see typecheck.c's enum_match_is_total and check_definite_return's doc. This
 * is the codegen-parity half of the pin: emitting the CHECK is not enough,
 * the generated C must also COMPILE under -Werror=return-type (the plain
 * dispatch lowers to a chained `if (subj == MEMBER)` ladder with no trailing
 * `else`, so unlike a wildcard's compiler-provable `if (1)` this is the shape
 * that actually needs the tail lower_native_error_bail now emits
 * unconditionally, not just under a fallible task) and RUN identically on
 * both backends. */
static void
test_codegen_enum_match_total_no_wildcard(void)
{
    assert_codegen("enum_match_total_no_wildcard");
}

/* The or-pattern twin: an arm's `|` alternatives each count toward coverage
 * (the union across arms), so this is ALSO total with no `case _:`. */
static void
test_codegen_enum_match_total_or_pattern(void)
{
    assert_codegen("enum_match_total_or_pattern");
}

/* Backlog #77 (filed from this L4 review): `check_pattern`'s PAT_OR/
 * PAT_LITERAL arm (typecheck.c) accepts a CROSS-enum literal alternative —
 * legal by the same rule that lets a cross-KIND literal (`case 5:` on a str
 * subject) match nothing — but the emitter used to lower it as a direct C
 * `==` between two DIFFERENT `enum` types (`-Werror=enum-compare`: GENERATED
 * C DID NOT COMPILE), and the VM's own fold (compiler.c's
 * pattern_never_matches) missed it too: it grouped every enum into one
 * PC_NUMBER class regardless of WHICH enum, so a same-ordinal cross-enum
 * alternative silently MATCHED at runtime instead of never matching. This
 * pin's Size.MEDIUM alternative shares GREEN's ordinal (1) on purpose —
 * classify(Color.GREEN) is the case that would have wrongly returned 1
 * either way (a VM false match, or a native compile failure) before the
 * fix. */
static void
test_codegen_enum_match_cross_enum_or_pattern(void)
{
    assert_codegen("enum_match_cross_enum_or_pattern");
}

/* Backlog #77's never-taken-arm shape: EVERY alternative of the arm names a
 * different enum than the subject, so the whole arm can never match — Size's
 * three ordinals (0, 1, 2) coincide with all three Color members in turn, so
 * a naive raw-ordinal fold would wrongly fire for every one of them. */
static void
test_codegen_enum_match_cross_enum_all_dead(void)
{
    assert_codegen("enum_match_cross_enum_all_dead");
}

/* Backlog #77 x L4: a TOTAL enum match (every member has a live, unguarded
 * arm, no `case _:`) where one arm's live member rides alongside a dead
 * cross-enum alternative. enum_match_is_total's coverage counting is
 * decl-pointer-identity based and already ignores the bogus alternative, so
 * totality holds unchanged — this pins that the emitted C still compiles
 * clean under -Werror=return-type once the dead alternative folds instead of
 * emitting an invalid comparison. */
static void
test_codegen_enum_match_cross_enum_total(void)
{
    assert_codegen("enum_match_cross_enum_total");
}

/* Backlog #77, review finding (second pass): a TUPLE position keeps its own
 * real C type (`velo__match<seq>.velo__p<k>` is `enum <Name>`, unlike a
 * list's int64 slot), so the identical -Werror=enum-compare hazard reaches
 * the inline literal test in lower_tuple_match_arm too — a site the first
 * pass's fold (lower_int_pattern_cond only) missed entirely. */
static void
test_codegen_enum_match_cross_enum_tuple_position(void)
{
    assert_codegen("enum_match_cross_enum_tuple_position");
}

/* Backlog #77, review finding (second pass): the DIVERGENCE discriminator. A
 * LIST element's int64 slot means this shape compiles on native regardless
 * of the fold, so a missing fold does not fail to compile — it silently
 * DIVERGES from the VM's answer instead (native ordinal-matches, VM does
 * not). Pins that lower_seq_elem_literal_cmp's fold keeps both backends
 * agreeing here too. */
static void
test_codegen_enum_match_cross_enum_list_element(void)
{
    assert_codegen("enum_match_cross_enum_list_element");
}

/* Backlog #77-RESIDUE: an enum-typed struct-FIELD literal, closing the
 * over-decline native_any_pattern_ok's int-only field admittance left open.
 * A CONCRETE-STRUCT-subject (XG1) field keeps its own real `enum <Name>` C
 * type just like a tuple position, so a cross-enum field literal reaches the
 * identical -Werror=enum-compare hazard lower_struct_match_arm now folds via
 * native_pattern_lit_dead. Size.SMALL's ordinal (0) coincides with
 * Color.RED's on purpose. */
static void
test_codegen_enum_match_cross_enum_struct_field(void)
{
    assert_codegen("enum_match_cross_enum_struct_field");
}

/* Backlog #77-RESIDUE, the sum (`any`) side: lower_any_match_arm reads the
 * field through the tagged `velo__obj` cast rather than a direct struct
 * pointer, but hits the identical hazard, now folded the same way. */
static void
test_codegen_enum_match_cross_enum_sum_field(void)
{
    assert_codegen("enum_match_cross_enum_sum_field");
}

static void
test_codegen_flags_enum(void)
{
    assert_codegen("flags_enum");
}

/* gitea #419: ABSOLUTE output, because both backends shared the truncation. */
static void
test_codegen_enum_wide_values(void)
{
    assert_codegen_out("enum_wide_values",
                       "12884901888\n3405691582\n-5000000000\n"
                       "9223372036854775807\n-9223372036854775807\n"
                       "4294967297\n3 2 1 4\nTrue False\n");
}

static void
test_codegen_enum_wide_sizeof(void)
{
    assert_codegen_out("enum_wide_sizeof", "8 4 16\n4294967296 1\n");
}

static void
test_codegen_enum_wide_flags(void)
{
    assert_codegen_out("enum_wide_flags", "1099511627777\nTrue False True\n"
                                          "2201170739201\n2199023255552\n"
                                          "3298534883329\n1101659111424\n");
}

/* gitea #422: INT64_MIN literals; ABSOLUTE output (both backends agree on
 * the wrap, so only fixed values prove the emitted C is right). */
static void
test_codegen_int64_min_literal(void)
{
    assert_codegen_out("int64_min_literal",
                       "-9223372036854775808\n-9223372036854775807\n"
                       "-9223372036854775808\n-9223372036854775807\n"
                       "True True 9223372036854775807\n"
                       "-9223372036854775808 -9223372036854775807 "
                       "9223372036854775807\n");
}

/* gitea #429 (#548 S2): a wrapping CONSTANT `+ - *` / unary `-` subtree prints
 * the one fold's value instead of a C constant overflow. ABSOLUTE output: the
 * wrap is the language's rule (DEC-548-1), so a shared wrong fold would pass a
 * VM diff. */
static void
test_codegen_int_const_wrap_fold(void)
{
    assert_codegen_out("int_const_wrap_fold",
                       "-9223372036854775808\n-9223372036854775808\n"
                       "-9223372036854775808\n9223372036854775807\n"
                       "-9223372036854775808\n"
                       "9223372036854775807 9223372036854775805\n"
                       "2 -4611686018427387904\n"
                       "-9223372036854775808 -9223372036854775807 6\n");
}

/* gitea #770: the constant fold sees through `~ & | ^`, so a wrapping `+ - *`
 * above one prints its folded value (ABSOLUTE output; fuzz seed 5063). */
static void
test_codegen_int_const_wrap_bitwise(void)
{
    assert_codegen_out("int_const_wrap_bitwise",
                       "9223372036854775745\n-9223372036854775808\n"
                       "-9223372036854775808\n-9223372036854775808\n"
                       "-9223372036854775808 -9223372036854775808\n"
                       "-9223372036854775808\n"
                       "-9223372036854775808 -9223372036854775808 "
                       "9223372036854775807\n"
                       "-9223372036854775808 -9223372036854775808\n"
                       "-5 4 3\n9223372036854775806\n"
                       "9223372036854775807 0\n");
}

/* gitea #771: a bool leaf or a constant conditional under a wrapping `+ - *`
 * folds like the VM (ABSOLUTE output). */
static void
test_codegen_int_const_wrap_bool(void)
{
    assert_codegen_out(
        "int_const_wrap_bool",
        "-9223372036854775808\n-9223372036854775808\n"
        "-9223372036854775808 -9223372036854775808\n"
        "-9223372036854775808\n-9223372036854775808\n"
        "-9223372036854775808\n-9223372036854775808\n"
        "-9223372036854775808\n-2\n9223372036854775806\n"
        "3 1\n5 7 -3 12\n"
        "9223372036854775807 9223372036854775807\n6\nTrue False\n");
}

/* gitea #581 (#548 S2): `~` on a bool converts to int first (the VM's B2I). */
static void
test_codegen_bool_tilde(void)
{
    assert_codegen_out("bool_tilde", "-2 -1 -1 -2 -1\n2 -1 -1\n-2 -1 -1 -2\n");
}

/* Slice 2 (first increment): a `sleep` park inside a top-level
 * `if`/`elif`/`else` branch lowers natively — the async emitter threads the
 * state split through the `if` (a manual goto machine) so the sleep is a resume
 * state. assert_codegen compiles and RUNS the generated C and diffs vs the VM,
 * covering a park in the then / else / a middle elif arm, a branch that returns
 * across the park, and two parks in one branch (the state-count recursion). */
static void
test_codegen_sleep_in_if(void)
{
    assert_codegen("sleep_in_if_then");
    assert_codegen("sleep_in_else");
    assert_codegen("sleep_in_elif_chain");
    assert_codegen("sleep_in_if_then_returns");
    assert_codegen("two_sleeps_in_if");
}

/* A `coop while` lowers to a native self-looping cooperative-yield state (the C
 * counterpart of OP_COOP_TICK): it yields at the back-edge past the reduction
 * budget and resumes at the loop top. assert_codegen compiles and RUNS the
 * generated C and diffs it against the VM — proving the yields are transparent
 * to the result and resume re-enters at the right iteration on both backends.
 */
static void
test_codegen_coop_while_native(void)
{
    assert_codegen("coop_while_native");
    assert_codegen("coop_while_with_body_branch");
}

/* Slice 2: a `sleep` park INSIDE a coop loop body — the "await each iteration"
 * shape. The loop carries two resume states (the budget yield at the loop top +
 * the sleep mid-body); on a sleep wake the machine re-enters mid-body and runs
 * to the back-edge. assert_codegen compiles+runs the C and diffs vs the VM,
 * covering coop for, coop while, two parks in one body, and a sleep in an if in
 * the body. */
/* A coop loop nested INSIDE an if branch — the coop-loop emitter is now folded
 * onto the unified walker, so a coop for/while can sit in control flow (the
 * if's manual-goto machine wraps the coop loop's budget-yield state). Also pins
 * that task_has_coop_loop finds the nested coop loop to declare the reduction
 * counter. */
static void
test_codegen_coop_loop_in_if(void)
{
    assert_codegen("coop_for_in_if");
    assert_codegen("coop_while_sleep_in_if");
}

/* gitea #689 end-to-end guard: five zero-delay parks wake in arm order,
 * absolute output (12345) on BOTH backends. Not the pin (a ns clock never ties;
 * the test_timer.c cases are) -- it matters on a coarse clock such as Windows.
 */
static void
test_codegen_sleep_zero_wake_order(void)
{
    assert_codegen_out("sleep_zero_wake_order", "12345\n");
}

/* A channel recv-loop nested inside an if branch — the recv-loop emitter is now
 * folded onto the unified walker (the last bespoke top-level-only park arm), so
 * a `while cond: t = recv(ch); …` can sit in control flow. */
static void
test_codegen_recv_loop_in_if(void)
{
    assert_codegen("recv_loop_in_if");
}

/* BY-REFERENCE channel elements. The sender deep-copies the value into a
 * transferable region and enqueues a {region, value} envelope pointer as the
 * channel's raw slot; the receiver adopts the region into its own pool (freed
 * at terminate) and frees the envelope. One case per element shape, since each
 * routes through a different copy helper — plus the two lifetime properties the
 * design turns on: the send is a SNAPSHOT (a later sender mutation cannot reach
 * the receiver), and an UNDELIVERED value is reclaimed at the minting task's
 * teardown through the channel's per-slot destructor (run under ASan/LSan). */
static void
test_codegen_chan_byref_str(void)
{
    assert_codegen("chan_byref_str");
}

static void
test_codegen_chan_byref_list_snapshot(void)
{
    assert_codegen("chan_byref_list_snapshot");
}

static void
test_codegen_chan_byref_struct(void)
{
    assert_codegen("chan_byref_struct");
}

/* gitea #732: `for x in ch` lowers natively -- a loop-head recv park whose
 * closed-and-drained edge ends the loop. ABSOLUTE values (the VM computes the
 * same number on its own; assert_codegen_value pins both to it). */
static void
test_codegen_chan_for_scalar_flow(void)
{
    assert_codegen_value("chan_for_scalar_flow", 338);
}

/* gitea #1800: `coop for x in ch` is the same loop plus the per-pass budget
 * yield: a 20000-element stream through a 2-slot channel crosses many slices,
 * and break / continue / return / a by-reference element leave it as in the
 * plain loop. ABSOLUTE value. */
static void
test_codegen_coop_chan_for_flow(void)
{
    assert_codegen_value("coop_chan_for_flow", 200014213);
}

/* gitea #828: the backend's "could sit behind this protocol" walks read the
 * CHECKER's satisfaction (receiver mutability included), not a name-only
 * superset. Two halves: the run (absolute 23, VM and native agree) and the
 * emission pin -- `Impostor` (same slot name and types, `mut self`) is no
 * protocol variant, so it keeps the flat crossing copy and gets no
 * map-threaded `__rec` worker, while `Good`, which does satisfy `Handler`,
 * does. PLANT: make codegen's protocol arm of struct_is_cgproto_variant
 * answer true unconditionally -> the Impostor needle appears. */
static void
test_codegen_protocol_satisfaction_checker_rule(void)
{
    assert_codegen_value("protocol_satisfaction_mut_self", 23);
    char *src = velo_case("codegen", "protocol_satisfaction_mut_self");
    TEST_ASSERT_NOT_NULL(src);
    char *text = emit_program_text(src);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_cguser_Good___I___copy___I___rec"),
        "a real satisfier is a protocol variant (map-threaded copy)");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_cguser_Impostor___I___copy___I___rec"),
        "a `mut self` impostor must not be treated as a variant");
    free(text);
    free(src);
}

/* gitea #994: the copy walk's memo lives for the whole emit, so a struct proved
 * under a sum or protocol frame that then answers false must be forgotten with
 * that frame: the value pins the run, the grep pins that no copy of the
 * uncopyable graph's `A` is emitted (present when a frame keeps the proof). */
static void
assert_no_copy_of_a(const char *name)
{
    assert_codegen_value(name, 9);
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL(src);
    char *text = emit_program_text(src);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cguser_A___I___copy___I___rec"),
                             name);
    free(text);
    free(src);
}

static void
test_codegen_copy_walk_memo_frame_fails(void)
{
    assert_no_copy_of_a("copy_walk_memo_sum_frame_fails");
    assert_no_copy_of_a("copy_walk_memo_protocol_frame_fails");
}

/* gitea #986: the buffered name caps. A function signature or a tuple shape
 * name under its cap lowers natively; one past it declines cleanly, never a
 * cg_fail inside the emitter. */
static void
test_codegen_name_caps(void)
{
    assert_codegen_value("native_fnsig_16_dict_params", 8);
    assert_codegen_gate_declines("native_fnsig_past_mangle_cap_declines", 16);
    assert_codegen_value("native_tuple_long_name_crosses_park", 12);
    assert_codegen_gate_declines("native_tuple_name_past_cap_declines", 12);
    assert_codegen_value("native_keyed_struct_long_name_lowers", 7);
    assert_codegen_gate_declines("native_keyed_struct_name_past_cap_declines",
                                 7);
    assert_codegen_gate_declines("native_derived_struct_name_past_cap_declines",
                                 1);
    assert_codegen_loaded_pure_value("native_derived_struct_long_name_lowers",
                                     5);
}

/* gitea #765: a chan-for's iterable is a SAFE mention, so a close after the
 * loop recycles its cell. The run (absolute 14) and the emission pin are the
 * two halves: the value pins the semantics, the grep pins that the recycle is
 * emitted (a lost recycle is a silent regression to pool-until-end-of-run). */
static void
test_codegen_chan_for_close_recycled(void)
{
    assert_codegen_value("chan_for_close_recycled", 14);
}

static void
test_codegen_chan_for_close_recycle_text(void)
{
    char *text = emit_program_text("\"\"\"m\"\"\"\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    ch: Chan[int] = Chan(4)\n"
                                   "    send(ch, 1)\n"
                                   "    mut t: int = 0\n"
                                   "    for v in ch:\n"
                                   "        t += v\n"
                                   "        break\n"
                                   "    close(ch)\n"
                                   "    return t\n");
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "velo_cgchan_close_recycle("),
                                 "a close after a chan-for must recycle");
    free(text);
    /* The loop AFTER the close, and an alias beside the loop: no recycle. */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    ch: Chan[int] = Chan(4)\n"
                             "    send(ch, 1)\n"
                             "    close(ch)\n"
                             "    mut t: int = 0\n"
                             "    for v in ch:\n"
                             "        t += v\n"
                             "    return t\n");
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cgchan_close_recycle("),
                             "a loop AFTER the close must not recycle");
    free(text);
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    ch: Chan[int] = Chan(4)\n"
                             "    ch2: Chan[int] = ch\n"
                             "    send(ch, 1)\n"
                             "    mut t: int = 0\n"
                             "    for v in ch:\n"
                             "        t += v\n"
                             "        break\n"
                             "    close(ch)\n"
                             "    return t + len(ch2)\n");
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cgchan_close_recycle("),
                             "an aliased channel must not recycle");
    free(text);
}

static void
test_codegen_chan_for_byref_elems(void)
{
    assert_codegen_value("chan_for_byref_elems", 12276089);
}

static void
test_codegen_chan_for_control_flow(void)
{
    assert_codegen_value("chan_for_control_flow", 683);
}

static void
test_codegen_chan_for_main_level(void)
{
    assert_codegen_value("chan_for_main_level", 15);
}

static void region_slot_case_c(const char *name, bool parity, char *buf,
                               size_t cap);

/* No `close` anywhere: the loop leaves by `break`; the closed latch stays off.
 */
static void
test_codegen_chan_for_no_close_break(void)
{
    assert_codegen_value("chan_for_no_close_break", 3);
}

/* The loop var of a consuming `for` rides a per-binding region SLOT (the
 * previous element's region is destroyed at each re-adopt); the escaping
 * loop var of chan_for_byref_elems' keep_pts gets none. */
static void
test_codegen_chan_for_region_slot(void)
{
    static char c[131072];
    region_slot_case_c("chan_for_region_slot", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *p___I___brgn;"),
                                 "the loop var did not get a slot field");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->p___I___brgn);"),
        "the adopt does not reclaim the previous region");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        12, refine_case_vm_result("chan_for_region_slot"), "value");
    region_slot_case_c("chan_for_byref_elems", true, c, sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "p___I___brgn"),
                             "an escaping loop var must not get a slot");
}

/* gitea #793 (04_generators_chan_regions.velo): a `const char *` @extern
 * handle as a by-reference channel element -- bare, in a List, in a struct
 * field -- and as a select capture. The envelope's `void *` slot discarded
 * the qualifier (-Wdiscarded-qualifiers, fatal under codegen_parity.cflags);
 * the send now casts at that one seam. ABSOLUTE: l[1] is the whole string. */
void
test_codegen_chan_const_handle(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_value("chan_const_handle", 11);
    assert_codegen_value("chan_const_handle_ask", 5);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* gitea #782: a by-reference await result rides its name's region SLOT
 * while the name is retyped (a str, a fresh Rec) between a resumable loop's
 * awaits -- the slot field exists, each adopt reclaims the previous region,
 * the other frame members hold no pointer into it (ASan-clean under
 * tools/parity-asan.sh), and the value is absolute:
 * ((10 + 2) * 10 + 11 + 4) * 10 + 12 + 4. */
static void
test_codegen_retype_frame_region_slot(void)
{
    static char c[131072];
    region_slot_case_c("retype_async_region_retype", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *v___I___brgn;"),
                                 "the retyped await bind did not get a slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->v___I___brgn);"),
        "the adopt does not reclaim the previous region");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "v___R___2"),
                                 "the retyped name has no second member");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1366, refine_case_vm_result("retype_async_region_retype"), "value");
}

/* gitea #800: TWO by-reference members of one name (a Rec and a Tag, the
 * name first an int) are AWAITED in turn on every pass of a resumable loop:
 * each await writes its OWN member (v___R___2 / v___R___3, never the bare
 * int member -- the park bind's spelling), and both adopt through the
 * name's ONE region slot, so each adopt destroys the region the previous
 * adopt -- through the OTHER member -- left there (ASan-clean under
 * tools/parity-asan.sh). Absolute value. */
static void
test_codegen_retype_frame_byref_slot_two_members(void)
{
    static char c[131072];
    region_slot_case_c("retype_async_byref_slot", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *v___I___brgn;"),
                                 "the retyped await binds got no slot");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        2, count_occurrences(c, "velo__t->v___I___brgn = velo__rgn;"),
        "both members' adopts must go through the one slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "v___R___2 = velo__pl.velo__v;"),
                                 "the Rec await does not write its member");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "v___R___3 = velo__pl.velo__v;"),
                                 "the Tag await does not write its member");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        7579, refine_case_vm_result("retype_async_byref_slot"), "value");
}

/* gitea #800: two `!` roots over parking calls bind one name at ONE ok type
 * and two error types -- each parks into the hidden union temp of its OWN
 * union C type (tryprop_root_union_temp). The value alone is no pin (the
 * two unions' layouts agree, so one shared temp also prints 536); the
 * declarations are. */
static void
test_codegen_tryprop_root_temp_per_union_type(void)
{
    static char c[131072];
    region_slot_case_c("tryprop_roots_two_error_types", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_cgeu_5_Bad_0_i64 v___I___eu;"),
                                 "the first root's temp is not its own type");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_cgeu_7_Worse_0_i64 v___I___eu2;"),
        "the second root's union type got no temp of its own");
}

/* gitea #800 (the #782 review's poison nit): at a generator's resume point
 * where a retyped name is LIVE at one member, its OTHER (stale) member is
 * poisoned like a dead local -- state 2 holds `v` as a str (read by the
 * last yield), so the bare int member `v` is overwritten with the trap
 * value there; before the per-member liveness only state 3 (`v` dead)
 * poisoned it. Absolute value: 42, 0, len("s42"), base 10. */
static void
test_codegen_retype_gen_stale_member_poison(void)
{
    static char c[131072];
    region_slot_case_c("retype_gen_stale_member_poison", true, c, sizeof c);
    const char *s2 = strstr(c, "case 2:");
    const char *s3 = s2 != NULL ? strstr(s2, "case 3:") : NULL;
    TEST_ASSERT_NOT_NULL_MESSAGE(s3, "no resume states 2 and 3");
    const char *poison = strstr(s2, "memset(&v, 0xA5, sizeof v);");
    TEST_ASSERT_TRUE_MESSAGE(poison != NULL && poison < s3,
                             "state 2 does not poison the stale int member");
    const char *p1 = strstr(c, "case 1:");
    TEST_ASSERT_NOT_NULL_MESSAGE(p1, "no resume state 1");
    const char *live = strstr(p1, "memset(&v, 0xA5, sizeof v);");
    TEST_ASSERT_TRUE_MESSAGE(live == poison,
                             "state 1 poisons the int member it still reads");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        4203, refine_case_vm_result("retype_gen_stale_member_poison"), "value");
}

/* A fault in the loop body: native and the VM fault at the same line. */
static void
test_codegen_chan_for_body_fault(void)
{
    assert_fault_position("chan_for_body_fault", "t += xs[v]");
}

/* gitea #732: a `select` capture of a struct (E6 admits one since #732). */
static void
test_codegen_select_struct_capture(void)
{
    assert_codegen_value("select_struct_capture", 3309);
}

static void
test_codegen_chan_byref_undelivered(void)
{
    assert_codegen("chan_byref_undelivered");
}

static void
test_codegen_chan_byref_sum(void)
{
    assert_codegen("chan_byref_sum");
}

static void
test_codegen_chan_byref_dict(void)
{
    assert_codegen("chan_byref_dict");
}

/* A container OF STRUCTS element. Its copy worker + container-copy helper are
 * emitted only for structs that cross a boundary, and the CHANNEL is one — a
 * gap that made this exact program emit a call to a never-defined
 * velo_cguser_copylist_Point___I___rec, so the generated C did not compile. */
static void
test_codegen_chan_byref_list_of_struct(void)
{
    assert_codegen("chan_byref_list_of_struct");
}

/* A by-reference send from a struct METHOD. program_any_fn's rule — "a method
 * body is scanned exactly like a task body" — is what the program-level helper
 * scans must obey; a task-only scan emitted C referencing an undefined
 * velo_cgproto_copy and omitted the region/envelope runtime entirely. */
static void
test_codegen_chan_byref_send_from_method(void)
{
    assert_codegen("chan_byref_send_from_method");
}

/* The remaining element shapes: a protocol, a Dict of structs, a Set of
 * structs. */
static void
test_codegen_chan_byref_protocol_and_struct_containers(void)
{
    assert_codegen("chan_byref_protocol_and_struct_containers");
}

/* A NON-OWNER that mints its own channel and leaves a value undelivered. Every
 * other by-reference case mints in a Domain-owning main and so frees its pool
 * at the drain-join; this exercises the terminate free instead, the only free
 * point a spawned child has. Neutering that free leaks 65760 bytes in 6
 * allocations under LSan (the pool, the queued envelope and its region). */
static void
test_codegen_chan_byref_nonowner_mints(void)
{
    assert_codegen("chan_byref_nonowner_mints");
}

/* A None element round-trips. cgchan.h documents a NULL envelope value as a
 * legitimate value rather than an OOM signal — the premise the send's error
 * handling is built on, and it was untested. (Only a struct and a sum admit
 * None at all; for str/list/dict/set the checker's assignable() rejects it —
 * the sum case is chan_byref_none_sum.) */
static void
test_codegen_chan_byref_none_struct(void)
{
    assert_codegen("chan_byref_none_struct");
}

/* A None reaching a velo_cgproto slot: a LET/assign, a `return` from a
 * sum-returning task, and a by-reference channel send — three of the several
 * such slots (the rest are covered by none_into_cgproto_slots). Each emitted a
 * bare NULL — a C type error against a {tag, obj} VALUE — because
 * native_expr_ok blanket-accepts a None node on the premise stated at its NONE
 * arm, that None only reaches a struct-typed slot. These pin the representation
 * that closed all three: {VELO_CGPROTO_NONE_TAG, NULL}. */
static void
test_codegen_sum_none_value(void)
{
    assert_codegen("sum_none_value");
}

/* The same representation in a PROTOCOL slot, plus `== None` reading the obj
 * rather than the tag (struct_index starts at 0, so no tag value can mean
 * None). */
static void
test_codegen_protocol_none_value(void)
{
    assert_codegen("protocol_none_value");
}

/* A method call on a None protocol must FAULT on both backends, not return a
 * zero. Its struct method reads no field on purpose: a field read is the usual
 * reason a program is fallible, and only a fallible program threads the
 * velo__err latch the dispatch helper's default arm faults through. Pins the
 * clause that makes a protocol method call fallible in its own right. */
static void
test_codegen_protocol_none_call_faults(void)
{
    assert_codegen("protocol_none_call_faults");
}

/* Two sequential Domain blocks in one task. Each inits the nursery, so each
 * must also fini it — once the child-id array became heap-allocated, a single
 * fini at terminate stranded every earlier block's array (256 B each). The VM
 * always finid at its DOMAIN_JOIN, so the backends had diverged on cleanup.
 *
 * Honest about what this pins: the RESULT is 4 either way, so this case only
 * proves the two-block shape lowers and the backends agree. The leak is caught
 * by LSan, which ctest does not run — see the residual list in
 * docs/release-0.1.0.md. */
static void
test_codegen_two_sequential_domains(void)
{
    assert_codegen("two_sequential_domains");
}

/* More concurrent children than the nursery's INITIAL tracking capacity (64):
 * the array doubles and the program works. It asserted a fault until that
 * capacity stopped being a hard cap — spawning past it used to corrupt the
 * heap, then (once the spawn reported rejections) raised cleanly, and now
 * simply succeeds. The case keeps 65 children alive at once rather than looping
 * 65 times, since it is the outstanding count that grows the array. */
static void
test_codegen_spawn_past_initial_child_cap(void)
{
    assert_codegen("spawn_past_initial_child_cap");
}

/* Parse case @p name ONCE; run the VM-vs-native parity assertion when
 * @p parity (an @extern case cannot — it neither runs on the VM nor links
 * natively without its library), then emit the generated C into @p buf for
 * the TEXT assertions. The region-slot tests below must inspect the text:
 * slot and pool compute the same ANSWER (the difference is when regions are
 * freed), so parity alone cannot tell which discipline a binding got — and
 * emit_c_text failing on a decline is also what stops a silently-declining
 * case from "passing" as a both-backends-fail parity accident. */
static void
region_slot_case_c(const char *name, bool parity, char *buf, size_t cap)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    if (parity) {
        assert_codegen_prog(prog, name);
    }
    emit_c_text(prog, buf, cap);
    /* A truncated read would let an ABSENCE assertion pass vacuously. */
    TEST_ASSERT_TRUE_MESSAGE(strlen(buf) < cap - 1, "emitted C truncated");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* A frame borrower (gitea #967) hands a copied argument's region to its
 * caller's pool only when the copy can hold a str, bytes or tuple a store
 * through the borrow could keep: a `List[int]` argument's region still dies
 * with the child (else a caller looping on the call grows its pool by one
 * region per call), a `List[str]` one joins the frame. */
static void
test_codegen_borrow_frame_arg_region(void)
{
    static char c[131072];
    region_slot_case_c("borrow_frame_copied_list_region_dies", true, c,
                       sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->xs___I___rgn);"),
        "a List[int] argument's region must die with the child");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions, "
                  "velo__t->xs___I___rgn)"),
        "a List[int] argument's region must not join the frame");
    region_slot_case_c("borrow_frame_copied_str_stored", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions, "
                  "velo__t->xs___I___rgn)"),
        "a List[str] argument's region must join the frame");
    /* A frame borrower keeps a consumed binding's region slot. */
    region_slot_case_c("borrow_frame_writer_keeps_region_slot", true, c,
                       sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *row___I___brgn;"),
                                 "a frame borrower lost its region slot");
    /* ...and so does one that is actually sync-called (a hidden spawn). */
    region_slot_case_c("borrow_frame_sync_called_keeps_region_slot", true, c,
                       sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *row___I___brgn;"),
                                 "a sync-called frame borrower lost its slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_task_keepalive(&velo__ch->velo__frame_keepalive"),
        "the case is no longer a frame borrower under a hidden spawn");
}

/* S4 (gitea #967): a read-only struct parameter of a parking callee is
 * handed over by pointer, no per-call deep copy; one whose callee's result
 * may share a value with it (H1) keeps the copy. */
static void
test_codegen_borrow_s4_copy_shape(void)
{
    static char c[131072];
    region_slot_case_c("borrow_s4_read_only_no_copy", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo__ch->b = b;"),
                                 "a read-only struct was not borrowed");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(c, "velo__ch->b = velo_cguser_Box___I___copy("),
        "a read-only struct was still copied");
    region_slot_case_c("borrow_s4_read_only_h1_keeps_copy", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo__ch->b = velo_cguser_Box___I___copy("),
        "H1 no longer keeps the copy");
}

/* A recv loop whose binding's every use CONSUMES the value: the escape gate
 * accepts it, so the adopt goes through the per-binding region SLOT — each
 * iteration destroys the previous region instead of pooling it until
 * terminate. Bounds a server loop's memory at one region per binding (the
 * growth 8719619 only shrank by a constant). */
static void
test_codegen_region_slot_recv_loop(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_recv_loop", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *m___I___brgn;"),
                                 "the binding did not get a slot field");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->m___I___brgn);"),
        "the adopt does not reclaim the previous region");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo__t->m___I___brgn = velo__env->velo__rgn;"),
        "the adopt does not park the new region in the slot");
}

/* MUST NOT RECLAIM: the recv binding is aliased (`t = s`), so the previous
 * region stays reachable across the next re-adopt — it must ride the POOL
 * (freed at terminate). Loosening the gate to accept this exact case is an
 * AddressSanitizer heap-use-after-free at the stale alias read (verified by
 * hand; see the case's docstring). The corpus half of the option-B design:
 * these declines are what a sharper future escape analysis must keep. */
static void
test_codegen_region_slot_declines_escape_alias(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_declines_escape_alias", true, c, sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s___I___brgn"),
                             "an aliased binding must not get a slot");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "brgn"), "no binding may get a slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions"),
        "the declined binding must fall back to the pool");
}

/* The rest of the must-not-reclaim corpus, one escape shape per binding:
 * container append, struct-field store (ctor arg), a by-ref-returning helper,
 * and a spawned child's SHARED str param (a spawn deep-copies struct/list
 * args, but a str rides by pointer — and the child outlives any re-adopt, so
 * the synchronous-call rule must not bless a spawn's inner CALL). Each name
 * is pinned individually so a failure says WHICH decline regressed. */
static void
test_codegen_region_slot_declines_escapes(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_declines_escapes", true, c, sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s1___I___brgn"), "aliased");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s2___I___brgn"), "appended");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s3___I___brgn"), "ctor-stored");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s4___I___brgn"),
                             "by-ref-returning helper");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s5___I___brgn"),
                             "spawn shares a str arg");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "brgn"), "no binding may get a slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions"),
        "the declined bindings must fall back to the pool");
}

/* The interprocedural arms hand a region pointer to a callee whose BODY the
 * gate never analyses; an @extern anywhere in the program is a sink such a
 * body can reach (a bodied one-hop wrapper, or a struct's __str__ under
 * print), and C code may retain the pointer past the call. Both shapes were
 * demonstrated heap-use-after-frees against a gate without this bound.
 * Text-pinned only: the case cannot run without the probe library. */
static void
test_codegen_region_slot_declines_extern_reach(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_declines_extern_reach", false, c, sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s___I___brgn"),
                             "extern-calling wrapper consumed the binding");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "b___I___brgn"),
                             "print ran an extern-calling __str__");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "brgn"), "no binding may get a slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions"),
        "the declined bindings must fall back to the pool");
}

/* The other side of that bound, and the reason it is a SINK test rather than a
 * PRESENCE one: an @extern whose every parameter is a C scalar can never be
 * handed a region pointer, so the interprocedural arms survive it. The case
 * declares AND CALLS a float -> float binding; its await binding is consumed
 * only interprocedurally (a word-returning helper), so it keeps its slot.
 * The parity half needs libffi — the ORACLE is the VM, which reaches an
 * @extern through it — but the TEXT pin, which is what says slot-not-pool,
 * runs everywhere. Its must-not-reclaim twin above is unaffected: every
 * extern there takes a `str`. */
static void
test_codegen_region_slot_numeric_extern(void)
{
    static char c[131072];
#if defined(VELO_LANG_HAVE_FFI)
    region_slot_case_c("region_slot_numeric_extern", true, c, sizeof c);
#else
    region_slot_case_c("region_slot_numeric_extern", false, c, sizeof c);
#endif
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *s___I___brgn;"),
                                 "a scalar-only extern must not disable the "
                                 "interprocedural reclaim arms");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->s___I___brgn);"),
        "the adopt does not reclaim the previous region");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "velo_lang_region_track(velo__regions"),
                             "the binding fell back to the unbounded pool");
}

/* gitea #85 (option A): the region-slot escape gate recurses into a callee's
 * OWN body instead of closing the interprocedural arms whenever ANY reachable
 * extern anywhere could take a pointer — see codegen_gate_escape.c's
 * callee_param_safe. Pin (a): a pointer-taking extern's mere PRESENCE,
 * unreached by the tracked binding's own call graph, must not disable reclaim —
 * the #45 measurement's own follow-up (an identical loop held N live regions at
 * N iterations under the old program-wide bound; see the case's docstring). */
static void
test_codegen_region_slot_extern_present_unreached(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_extern_present_unreached", false, c,
                       sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *s___I___brgn;"),
                                 "an unreached extern must not disable the "
                                 "interprocedural reclaim arms");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->s___I___brgn);"),
        "the adopt does not reclaim the previous region");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "velo_lang_region_track(velo__regions"),
                             "the binding fell back to the unbounded pool");
}

/* Pin (b): a one-hop wrapper that hands a pointer-taking-shaped extern only a
 * SCALAR derived from the tracked value (its len), never the value's own
 * pointer, must still let the caller's binding reclaim — proving the
 * recursion follows what actually crosses into the extern, not merely
 * whether the wrapper calls one at all. */
static void
test_codegen_region_slot_wraps_extern_by_scalar(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_wraps_extern_by_scalar", false, c,
                       sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *s___I___brgn;"),
                                 "a wrapper that only derives a scalar must "
                                 "not disable the caller's reclaim");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->s___I___brgn);"),
        "the adopt does not reclaim the previous region");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "velo_lang_region_track(velo__regions"),
                             "the binding fell back to the unbounded pool");
}

/* Pin (d), the admit half: a TWO-HOP interprocedural chain must still
 * reclaim — the recursion has to walk both frames (main -> outer -> inner),
 * not just one, and the absolute VALUE guards against a shared wrong answer
 * parity alone cannot see. */
static void
test_codegen_region_slot_two_hop_chain(void)
{
    static char c[131072];
    assert_codegen_value("region_slot_two_hop_chain", 21);
    region_slot_case_c("region_slot_two_hop_chain", false, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *s___I___brgn;"),
                                 "a two-hop-safe chain must still reclaim");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->s___I___brgn);"),
        "the adopt does not reclaim the previous region");
}

/* Pin (d), the decline half: a mutually recursive pair carrying the tracked
 * value must decline (the visited-stack cycle rule — see callee_param_safe's
 * doc comment for why an unresolved cycle cannot be treated as "safe"
 * optimistically). The teeth on "no infinite recursion": this program
 * compiles, runs, and both backends agree at all — a runaway walk here would
 * hang the COMPILER, not merely mis-answer. */
static void
test_codegen_region_slot_mutual_recursion_declines(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_mutual_recursion_declines", true, c,
                       sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "s___I___brgn"),
                             "a mutually recursive chain must not get a slot");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "brgn"), "no binding may get a slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions"),
        "the declined binding must fall back to the pool");
}

/* Pin (e), the admit half: a struct's `__str__` that reads only its own WORD
 * fields must let print(p) consume the binding — not just an ABSENT
 * `__str__` (region_slot_recv_loop's Msg has none at all, so it never
 * exercised print_arg_str_safe's callee_param_safe recursion into a real
 * method body). */
static void
test_codegen_region_slot_print_str_admits(void)
{
    static char c[131072];
    assert_codegen_value("region_slot_print_str_admits", 9);
    region_slot_case_c("region_slot_print_str_admits", false, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *p___I___brgn;"),
                                 "a self-contained __str__ must still let "
                                 "print consume the binding");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->p___I___brgn);"),
        "the adopt does not reclaim the previous region");
}

/* Pin (f): a protocol-dispatched call on the tracked binding is checked
 * against EVERY implementation (receiver_call_consumes_binding_safely ->
 * proto_dispatch_impls -> callee_param_safe per impl), because the runtime
 * tag decides which one runs. The case deliberately mixes one safe
 * implementation with one escaping one (see its docstring): the decline is
 * because the impl set is mixed -- Leaky genuinely escapes -- not because
 * protocol dispatch is refused as such (both impls safe -> the slot is
 * admitted; measured in the #85 review). */
static void
test_codegen_region_slot_protocol_dispatch_declines(void)
{
    static char c[131072];
    region_slot_case_c("region_slot_protocol_dispatch_declines", false, c,
                       sizeof c);
    TEST_ASSERT_NULL_MESSAGE(
        strstr(c, "who___I___brgn"),
        "a protocol-dispatched receiver must not get a slot");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_lang_region_track(velo__regions"),
        "the declined binding must fall back to the pool");
}

/* Coop loops inside a `with Domain()` block — the Domain-body coop arm
 * (domain_branch_ok routes a flag-set loop through native_coop_*_ok with the
 * in_domain body split, exactly as native_park_loop_ok already did for plain
 * park-loops). The emitter needed nothing: emit_async_branch's coop arm
 * already served the Domain body. Four shapes: spawn+await per iteration
 * (for and while), a bare-sleep body, and nested coop loops with the await
 * innermost. */
static void
test_codegen_coop_await_in_domain(void)
{
    assert_codegen("coop_await_in_domain");
}
static void
test_codegen_coop_while_await_in_domain(void)
{
    assert_codegen("coop_while_await_in_domain");
}
static void
test_codegen_coop_sleep_in_domain(void)
{
    assert_codegen("coop_sleep_in_domain");
}
static void
test_codegen_nested_coop_await_in_domain(void)
{
    assert_codegen("nested_coop_await_in_domain");
}
/* A select in the coop body (its re-polling park + the budget yield as
 * separate states) — pinned because the slice's own probing wrongly believed
 * it declined (a parse error masqueraded as a gate decline). */
static void
test_codegen_coop_select_in_domain(void)
{
    assert_codegen("coop_select_in_domain");
}
/* break/continue threaded out of the coop Domain body via park-bearing ifs;
 * break lands before the drain-join, so children are still joined. */
static void
test_codegen_coop_break_in_domain(void)
{
    assert_codegen("coop_break_in_domain");
}

/* A coop Domain loop awaiting a BY-REF (str) result each iteration — the
 * growth shape the per-binding region slot exists for, natively reachable
 * only now that the Domain admits coop loops. Parity plus a text pin that
 * the consumed-only binding actually got its slot (each re-adopt reclaims
 * the previous iteration's region instead of pooling it until terminate). */
static void
test_codegen_coop_byref_await_slot_in_domain(void)
{
    static char c[131072];
    region_slot_case_c("coop_byref_await_slot_in_domain", true, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo_region_t *s___I___brgn;"),
                                 "the loop binding did not get a slot field");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo_region_destroy(velo__t->s___I___brgn);"),
        "the adopt does not reclaim the previous iteration's region");
    /* The destroy alone also matches the terminate-path destroy; the park
     * into the slot is what proves the ADOPT took the slot branch. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, "velo__t->s___I___brgn = velo__rgn;"),
        "the adopt does not park the new region in the slot");
}

/* gitea #393: a future awaited TWICE answers the same value natively, as on
 * the VM (the VM is the spec — result_holder_double_await). Each case pins the
 * VM's ABSOLUTE answer, then parity. Before the fix every by-ref kind aborted
 * natively (rc 134: the second read re-adopted an ADOPTED region). */
static void
test_codegen_double_await_same_int(void)
{
    assert_codegen_value("double_await_same_int", 34);
}

static void
test_codegen_double_await_same_str(void)
{
    assert_codegen_value("double_await_same_str", 22);
}

static void
test_codegen_double_await_same_list(void)
{
    assert_codegen_value("double_await_same_list", 33);
}

static void
test_codegen_double_await_same_struct(void)
{
    assert_codegen_value("double_await_same_struct", 77);
}

static void
test_codegen_double_await_same_set(void)
{
    assert_codegen_value("double_await_same_set", 33);
}

static void
test_codegen_double_await_same_dict(void)
{
    assert_codegen_value("double_await_same_dict", 22);
}

static void
test_codegen_double_await_same_tuple(void)
{
    assert_codegen_value("double_await_same_tuple", 34);
}

static void
test_codegen_double_await_same_sum(void)
{
    assert_codegen_value("double_await_same_sum", 33);
}

static void
test_codegen_double_await_branches_list(void)
{
    assert_codegen_value("double_await_branches_list", 33);
}

static void
test_codegen_double_await_outer_loop_struct(void)
{
    assert_codegen_value("double_await_outer_loop_struct", 42);
}

static void
test_codegen_double_await_after_select_str(void)
{
    assert_codegen_value("double_await_after_select_str", 22);
}

static void
test_codegen_double_await_after_select_sum(void)
{
    assert_codegen_value("double_await_after_select_sum", 66);
}

static void
test_codegen_double_await_errunion(void)
{
    assert_codegen_value("double_await_errunion", 33);
}

/* The slot half of #393: parity alone cannot see a slot over a SHARED region
 * (the freed region usually still holds the right bytes — parity-asan is what
 * reads it as a use-after-free), so pin the classification in the text too:
 * a binding that re-reads an outer future, or shares a future with a second
 * read, must take the pool path. */
static void
test_codegen_double_await_outer_loop_slot(void)
{
    static char c[131072];
    assert_codegen_value("double_await_outer_loop_slot", 6);
    region_slot_case_c("double_await_outer_loop_slot", false, c, sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "brgn"),
                             "a re-read of an outer future got a region slot");
}

static void
test_codegen_double_await_two_reads_slot(void)
{
    static char c[131072];
    assert_codegen_value("double_await_two_reads_slot", 16);
    region_slot_case_c("double_await_two_reads_slot", false, c, sizeof c);
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "brgn"),
                             "a twice-read future's binding got a region slot");
}

/* Lazy-generators slice 1 review pins: a SPAWNED generator flows through the
 * ASYNC emitter, which needs its own collector frame and result publication
 * (both were missing — the emitted C did not compile while 95/95 stayed
 * green, because no corpus case spawned a generator); plus the float-widening
 * representation agreement between the backends' element-kind choices. */
static void
test_codegen_gen_spawn_await(void)
{
    assert_codegen("gen_spawn_await");
}
static void
test_codegen_gen_escape_kinds_free(void)
{
    /* gitea #571: every escape out of a lazy pull — return, fail, `!`, a
     * fallible pull's own failure inside an outer lazy loop, break, a
     * labelled break / continue out of the outer loop — 200 times each;
     * natively the instance is a C block local, so parity plus the ASan
     * tier (codegen_parity_asan) are the native half of the pin, the VM's
     * pool high-water mark (test_vm_gen_escape_kinds_free) the VM half. */
    assert_codegen("gen_escape_kinds_free");
}

/* gitea #563 S1 review: return / break / continue out of a `*args` /
 * `**kwargs` generator loop (collected eagerly by both backends) — the VM,
 * reading the exit plan, once refused it as a loop-lowering disagreement. */
static void
test_codegen_gen_eager_varargs_escapes(void)
{
    assert_codegen("gen_eager_varargs_escapes");
}
static void
test_codegen_gen_spawn_early_return(void)
{
    assert_codegen("gen_spawn_early_return");
}
static void
test_codegen_gen_yield_widens_float(void)
{
    assert_codegen("gen_yield_widens_float");
}

/* THE LAZY FLIP (lazy-generators slice 2): `for x in g(...)` pulls one
 * element per iteration on BOTH backends — the print-bearing cases pin the
 * producer/consumer INTERLEAVING via the full-stream compare (the
 * observable that separates lazy from eager), break stops production, an
 * infinite generator terminates under break (it HUNG eagerly), delegation
 * (recursive included) streams, a yielded struct survives past the loop
 * (the consumer-pool deep-copy / caller-arena lifetime tooth), and every
 * non-for-in use keeps the eager collection. */
static void
test_codegen_gen_lazy_interleave(void)
{
    assert_codegen("gen_lazy_interleave");
}
static void
test_codegen_gen_lazy_break_stops(void)
{
    assert_codegen("gen_lazy_break_stops");
}
static void
test_codegen_gen_lazy_infinite(void)
{
    assert_codegen("gen_lazy_infinite");
}
static void
test_codegen_gen_lazy_delegate(void)
{
    assert_codegen("gen_lazy_delegate");
}
static void
test_codegen_gen_lazy_recursive_delegate(void)
{
    assert_codegen("gen_lazy_recursive_delegate");
}

/* gitea #568 S2: the step persists only the gen plan's LIVE SET. The case
 * runs against the VM (every post-resume read agrees -- with the poison
 * below compiled in, as every harness compiles generated C without
 * NDEBUG), and the emitted TEXT pins the cut itself: `scratch`, read only
 * before the first yield, is no state-struct member, while `last` (live at
 * one point) and the range cursor `i` are. And THE EMITTED POISON
 * (DEC-568-5 (a)): a resume state overwrites what it did not persist --
 * an int / pointer with 0xA5 bytes, a float with a signalling NaN -- under
 * an emitted `#if !defined(NDEBUG)`, so the --emit-c text is the same
 * whatever velo was built as. */
static void
test_codegen_gen_live_set_cut(void)
{
    assert_codegen("gen_live_set_cut");
    char *src = velo_case("codegen", "gen_live_set_cut");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char c[131072];
    emit_c_text(prog, c, sizeof c);
    const char *st = strstr(c, "\nstruct velo_gen_g___I___t {");
    TEST_ASSERT_NOT_NULL_MESSAGE(st, "no state struct for g");
    const char *end = strstr(st, "\n};");
    TEST_ASSERT_NOT_NULL(end);
    char body[1024];
    size_t len = (size_t)(end - st);
    TEST_ASSERT_TRUE(len < sizeof body);
    memcpy(body, st, len);
    body[len] = '\0';
    TEST_ASSERT_NULL_MESSAGE(strstr(body, " scratch;"),
                             "a local dead at every resume point is still "
                             "a state-struct member");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body, " last;"),
                                 "a local live at one point is no member");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body, " i;"),
                                 "the range cursor's variable is no member");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body, " acc;"),
                                 "a loop-carried local is no member");
    const char *guard = strstr(c, "\n#if !defined(NDEBUG)\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(guard, "no emitted NDEBUG poison guard");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(guard, "memset(&scratch, 0xA5, sizeof scratch);"),
        "a dead int local is not poisoned at a resume point");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(guard, "memset(&last, 0xA5, sizeof last);"),
        "a member dead at a resume point is not poisoned there");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(guard, "memcpy(&f, &velo__gp, sizeof f);"),
        "a dead float local is not poisoned with the signalling NaN");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* gitea #103: the shared VELO_GEN_MAX_PULL_DEPTH cap's own fault TEXT,
 * pinned literally rather than merely "the VM faulted" — so a future
 * rename/renumber of the shared constant (vm.c and gen_depth.h) is caught
 * here instead of silently drifting the two backends' reported cap apart.
 * Native carries no per-fault MESSAGE channel (T2b: position and exit
 * status are the whole native report, by design — see
 * tests/system/codegen_driver.c's own comment), so only the VM side has a
 * literal string to assert; the sibling assert_fault_position call below
 * is what pins native's half (its agreeing POSITION, and — because a crash
 * leaves native's stdout empty instead of printing it — that native did
 * NOT segfault taking the cap). */
static void
assert_gen_delegate_depth_message(const char *name, const char *expect_msg)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag), name);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expect_msg, diag.msg, name);
    velo_lang_loaded_free(&loaded);
}
static void
test_codegen_gen_lazy_delegate_depth_under_cap(void)
{
    /* 190 delegation levels stays comfortably under the cap (200) — an
     * ABSOLUTE expectation (assert_codegen_value), not merely a differential
     * one, so a shared-wrong-answer regression in the depth counter itself
     * (e.g. off-by-one on the boundary) cannot hide behind two backends
     * agreeing on the wrong sum. 190+189+...+0 = 190*191/2 = 18145. */
    assert_codegen_value("gen_lazy_delegate_depth_under_cap", 18145);
}
static void
test_codegen_gen_lazy_delegate_depth_over_cap_faults(void)
{
    assert_gen_delegate_depth_message(
        "gen_lazy_delegate_depth_over_cap_faults",
        "generator delegation nested too deep (max 200)");
    /* gitea #360/#234: blamed at the delegating `yield from` itself (the
     * recursive call the cap actually refuses), not at this for-loop — see
     * the ruling note above test_codegen_gen_eager_delegate_depth_boundary_
     * faults below for the full argument and why this needle CHANGED from
     * the consumer's own `for v in cd(250):` line. */
    assert_fault_position("gen_lazy_delegate_depth_over_cap_faults",
                          "yield from cd(n - 1)");
}
/* gitea #103 review round 1 Blocker: the EXACT boundary, both consumption
 * styles. The VM's gen_pull counts every pull uniformly — the consumer's
 * own outermost one included (VELO_OP_GEN_NEXT and GEN_COLLECT both call
 * it) — so a chain of N delegations plus that outermost pull is N+1
 * levels; 199 delegations (200 levels total) is the deepest that is still
 * admitted, and 200 delegations (201 levels) is the first refused. Native
 * must count the SAME way on both its consumption paths: the lazy for-in's
 * top-level pull (lower_native_for) and the eager List[T]-binding's own
 * outermost level (emit_native_task_one) are two SEPARATE code paths (the
 * eager one inlines this generator's own first yield with no _step call at
 * all), so each gets its own pair of pins rather than assuming a fix to
 * one covers the other. */
static void
test_codegen_gen_lazy_delegate_depth_boundary_ok(void)
{
    assert_codegen_value("gen_lazy_delegate_depth_boundary_ok", 19900);
}
static void
test_codegen_gen_lazy_delegate_depth_boundary_faults(void)
{
    assert_gen_delegate_depth_message(
        "gen_lazy_delegate_depth_boundary_faults",
        "generator delegation nested too deep (max 200)");
    /* gitea #360/#234, same needle change as the over-cap case above. */
    assert_fault_position("gen_lazy_delegate_depth_boundary_faults",
                          "yield from cd(n - 1)");
}
static void
test_codegen_gen_eager_delegate_depth_boundary_ok(void)
{
    assert_codegen_value("gen_eager_delegate_depth_boundary_ok", 19900);
}
/* gitea #103 review round 1 found a SEPARATE, pre-existing divergence here
 * (recorded in the superseded comment this replaces): the VM used to always
 * name the outermost GEN_NEXT/GEN_COLLECT call (here, `main`'s own
 * `xs: List[int] = cd(200)`) for ANY fault reached through a generator pull,
 * while native's `velo_user_cd` — a plain recursive C function for the eager
 * path — already named its OWN innermost recursive statement (`yield from
 * cd(n - 1)`), because each level's own fault edge records its own site.
 *
 * gitea #360/#234 RULED this for every generator fault, not only the depth
 * cap: a fault is blamed at the faulting statement INSIDE the generator, on
 * both backends, exactly as an ordinary call already blames its callee. The
 * VM's gen_pull (vm.c) now preserves a pulled sub-VM's own diag position
 * instead of overwriting it with the consumer's; native's generator-step
 * emitter (emit_gen_branch, codegen_async_gen.c) now records a `yield`'s and a
 * delegating `yield from`'s own site the same way lower_native_stmt already
 * does for an ordinary statement — it never did, which is the ROOT of the
 * old divergence this comment used to describe. The depth cap itself has no
 * single faulting statement of its own (gen_pull's VELO_GEN_MAX_PULL_DEPTH
 * check refuses before running anything), so both backends settle on
 * whichever delegating statement's recursive pull actually trips it — here,
 * always `yield from cd(n - 1)`, since `cd` delegates into itself and every
 * level shares that one line. Tightened from a bare "native reported SOME
 * position" check to assert_fault_position, which now also demands the VM
 * agrees — see fault_position_gen_* in tests/lang_cases/codegen/ for
 * the plainer (non-cap) generator-fault pins this same ruling needed. */
static void
test_codegen_gen_eager_delegate_depth_boundary_faults(void)
{
    assert_gen_delegate_depth_message(
        "gen_eager_delegate_depth_boundary_faults",
        "generator delegation nested too deep (max 200)");
    assert_fault_position("gen_eager_delegate_depth_boundary_faults",
                          "yield from cd(n - 1)");
}
/* gitea #646: the eager form's depth rule with NO delegation site in the
 * program -- `xs: List[int] = cd(n - 1)` inside cd. Before the fix the
 * eager form entered the shared counter only when the program was
 * otherwise fallible, so native returned all 301 elements of cd(300) while
 * the VM faulted. ABSOLUTE on both sides of the boundary: the value at
 * 199, the VM's literal cap message and the agreeing fault position (the
 * recursive collect itself) at 200. */
static void
test_codegen_gen_eager_collect_depth_boundary_ok(void)
{
    assert_codegen_value("gen_eager_collect_depth_boundary_ok", 19900);
}
static void
test_codegen_gen_eager_collect_depth_boundary_faults(void)
{
    assert_gen_delegate_depth_message(
        "gen_eager_collect_depth_boundary_faults",
        "generator delegation nested too deep (max 200)");
    assert_fault_position("gen_eager_collect_depth_boundary_faults",
                          "xs: List[int] = cd(n - 1)");
}
/* gitea #103 review round 2 Blocker: the THREAD-local leak repro, PROVEN
 * to reproduce the review's report — reverted to c519e50e (round 1's
 * fix, before this round's single-exit-label fix) in a scratch copy,
 * tools/parity.sh on this exact case gave `DIVERGE native=''(rc=1)
 * vm='250002'(rc=0)`, matching the review's own n=199 finding. 250
 * CAUGHT `fail`s from an eagerly-bound fallible generator, each an exit
 * this round's fix must route through velo__gen_leave, followed by one
 * wholly unrelated shallow delegation — an ABSOLUTE value
 * (assert_codegen_value), not merely a differential pass, so both
 * backends spuriously agreeing on a faulted (or truncated) answer would
 * not hide behind each other. */
static void
test_codegen_gen_eager_fail_no_leak(void)
{
    assert_codegen_value("gen_eager_fail_no_leak", 250002);
}
/* gitea #645: the `!` (TRYPROP) twin of gen_eager_fail_no_leak -- the
 * eager collect's propagate edge (lower_eu_propagate_proto) must leave
 * through velo__gen_leave too. ABSOLUTE: 300 catches, last why 2, then
 * evens(4)'s 0 + 2. Before the fix native exited 1 with no output. */
static void
test_codegen_gen_eager_propagate_no_leak(void)
{
    assert_codegen_value("gen_eager_propagate_no_leak", 300022);
}
static void
test_codegen_gen_lazy_struct_kept(void)
{
    assert_codegen("gen_lazy_struct_kept");
}
static void
test_codegen_gen_eager_uses_unchanged(void)
{
    assert_codegen("gen_eager_uses_unchanged");
}
static void
test_codegen_gen_lazy_range_stop_once(void)
{
    assert_codegen("gen_lazy_range_stop_once");
}
static void
test_codegen_gen_lazy_method_interleave(void)
{
    assert_codegen("gen_lazy_method_interleave");
}
static void
test_codegen_gen_lazy_method_delegate_shared_name(void)
{
    assert_codegen("gen_lazy_method_delegate_shared_name");
}
/* LAZY-GEN-RESIDUE (a): the three call shapes that used to collect eagerly —
 * a keyword-argument call, a call omitting a defaulted parameter, and a
 * MODULE-DOTTED call (the cross-module one below, which no lang case can
 * carry). Parity proves the two backends agree and the C compiles and runs;
 * only the LITERAL-STREAM pins in test_lang_vm can prove laziness, since two
 * eager backends agree with each other. */
static void
test_codegen_gen_lazy_kwarg_interleave(void)
{
    assert_codegen("gen_lazy_kwarg_interleave");
}
static void
test_codegen_gen_lazy_default_interleave(void)
{
    assert_codegen("gen_lazy_default_interleave");
}
static void
test_codegen_gen_lazy_kwarg_infinite(void)
{
    assert_codegen("gen_lazy_kwarg_infinite");
}
static void
test_codegen_gen_lazy_vararg_stays_eager(void)
{
    assert_codegen("gen_lazy_vararg_stays_eager");
}
static void
test_codegen_gen_method_protocol_eager(void)
{
    assert_codegen("gen_method_protocol_eager");
}

/* LAZY-GEN-RESIDUE (b): the three BODY SHAPES the step walker used to
 * decline — a `match` with yielding arms, a `for` over an indexed
 * list/string/set, and break/continue at nested depth inside a yield-bearing
 * loop. Each ran on the identically-lazy VM, so every one of these was a
 * DECLINE (safe) rather than a wrong answer; what these cases prove is that
 * the widened step transform AGREES with it, compiles, and runs. The
 * order-observable half — that the widened shapes still pull lazily rather
 * than collecting — is pinned literally in test_lang_vm
 * (gen_lazy_{match,list,ctrl}_stream), since two eager backends would agree
 * with each other here. */
static void
test_codegen_gen_lazy_match_arms(void)
{
    assert_codegen("gen_lazy_match_arms");
}
static void
test_codegen_gen_lazy_match_str_delegate(void)
{
    assert_codegen("gen_lazy_match_str_delegate");
}
static void
test_codegen_gen_lazy_match_eu(void)
{
    assert_codegen("gen_lazy_match_eu");
}
static void
test_codegen_gen_lazy_for_list(void)
{
    assert_codegen("gen_lazy_for_list");
}
static void
test_codegen_gen_lazy_for_struct_list(void)
{
    /* Review nit on the velofmt dogfood: the combination that slice
     * exercises in anger — an indexed for over a List[STRUCT] holding a
     * yield-bearing nested while — was pinned only by the whole-app
     * gates. This case is the shape without the app. */
    assert_codegen("gen_lazy_for_struct_list");
}

static void
test_codegen_gen_lazy_for_string_set(void)
{
    assert_codegen("gen_lazy_for_string_set");
}
static void
test_codegen_gen_lazy_for_list_mutated(void)
{
    assert_codegen("gen_lazy_for_list_mutated");
}
static void
test_codegen_gen_lazy_loop_ctrl(void)
{
    assert_codegen("gen_lazy_loop_ctrl");
}
static void
test_codegen_gen_lazy_loop_ctrl_defer(void)
{
    assert_codegen("gen_lazy_loop_ctrl_defer");
}
static void
test_codegen_gen_lazy_deleg_loop_ctrl(void)
{
    assert_codegen("gen_lazy_deleg_loop_ctrl");
}

/* A break buried in a generator's match arm LOWERS since gitea #563 S6:
 * emit_gen_match walks its arms with the enclosing loop context (as
 * emit_async_match has since gitea #309), so the break is the step walker's
 * own goto. Until S6 the arms walked context-free and this program declined;
 * the second source (the same break one level up, in a plain `if`) was its
 * admitted control. Both lower now; the runtime answers are pinned by the
 * s6_gen_match_arm_break / s6_gen_named_jumps codegen-parity cases. */
static void
test_codegen_gen_lazy_break_in_match_lowers(void)
{
    static const char *srcs[] = {
        /* break buried in a match arm */
        "\"\"\"m\"\"\"\n"
        "task g() -> yields int:\n    \"\"\"d\"\"\"\n"
        "    for i in range(10):\n"
        "        yield i\n"
        "        match i:\n"
        "            case 3:\n                break\n"
        "            case _:\n                pass\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    mut total: int = 0\n"
        "    for v in g():\n        total += v\n"
        "    return total\n",
        /* the SAME break one level up, in an `if`: admitted (the control) */
        "\"\"\"m\"\"\"\n"
        "task g() -> yields int:\n    \"\"\"d\"\"\"\n"
        "    for i in range(10):\n"
        "        yield i\n"
        "        if i == 3:\n            break\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    mut total: int = 0\n"
        "    for v in g():\n        total += v\n"
        "    return total\n",
    };
    for (size_t i = 0; i < sizeof srcs / sizeof srcs[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[i], strlen(srcs[i]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, crc,
            i == 0 ? "a break in a generator's match arm lowers natively"
                   : "the same break in an `if` still lowers natively");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* gitea #63 slice 1: the CHECKER accepts a named break/continue. AT SLICE 1
 * neither native path could lower one — plain C `break;`/`continue;` (sync)
 * has no labeled form at all, and `loop_ctx_t` (async) did not chain past
 * its own loop level — so the gate declined every named target,
 * unconditionally. Slice 3 lifted that for the ASYNC path only. THIS TEST
 * used to pin the half slice 3 left untouched (a named target reached while
 * gating a genuinely SYNC task still declined) — slice 4 closed that half
 * (codegen.c grew its own per-loop label chain), so its old `declines[]`
 * expectations (true, true, false) are no longer a fact about the compiler;
 * the RETIRED test's three programs are now three of the admitted shapes
 * below instead (mirroring how S2 retired test_vm_named_loop_decline rather
 * than leave a pin asserting a message that no longer fires). Replaced by
 * test_codegen_named_loop_sync_admits, which diffs the SAME shapes (plus the
 * genuinely multi-level ones this unit-only version could never check)
 * against the VM via assert_codegen — a stronger pin than "declines: yes/no"
 * ever was, now that there is a real native answer to compare. */

/* gitea #63 slice 4 — the SYNC native backend (codegen.c) now lowers a named
 * break/continue too: an UNNAMED or SAME-LEVEL-named target still lowers to
 * the literal C `break;`/`continue;` it always did (byte-identical to an
 * unlabeled one — named_loop_sync_same_level is the control proving that),
 * and only a genuinely multi-level jump ever synthesizes a `goto` to a
 * lazily-computed label. Each case below diffs the native answer against the
 * VM (assert_codegen), pinning docs/named-loops.md's slice-4 as-landed note:
 * the trivial same-level case, a genuine multi-level break AND the
 * continue-to-name asymmetry, TWO intervening levels (the VM's own
 * depth-3 finding — a break's leaked residue is unobservable, so this is a
 * CONTINUE, which re-enters the nest and would accumulate a miss instead of
 * hiding it), a break buried in a `match` arm (sync's `match` is plain
 * `if`-chains, never a `switch`, so this threads with no special casing —
 * unlike the async backend's own match-arm burial fence), the LIFO defer
 * order across two loop levels, a `with <file>` block (which is no longer
 * its own AST kind by codegen time, so this is really the defer-unwind
 * pinned again under a fallible task), and a for-GENERATOR loop as both a
 * continue's TARGET and an INTERVENING level a break crosses (each lowers to
 * its own real C block with its own closing brace, so the label/goto
 * machinery needs no generator-specific case at all). */
static void
test_codegen_named_loop_sync_admits(void)
{
    assert_codegen("named_loop_sync_same_level");
    assert_codegen("named_loop_sync_same_level_continue");
    assert_codegen("named_loop_sync_break_multilevel");
    assert_codegen("named_loop_sync_continue_multilevel");
    assert_codegen("named_loop_sync_depth3_continue");
    assert_codegen("named_loop_sync_match_arm");
    assert_codegen("named_loop_sync_defer_lifo");
    assert_codegen("named_loop_sync_with_file");
    /* Temp file written into the CWD by the .velo program itself (gitea
     * #149; the language has no file-delete builtin). */
    (void)remove("velo_named_loop_sync_wf.tmp");
    assert_codegen("named_loop_sync_gen_continue_target");
    assert_codegen("named_loop_sync_gen_intervening");
}

/* gitea #63 slice 3: the ASYNC native backend's loop_ctx_t now chains, so a
 * named break/continue reached while gating an async-eff task lowers rather
 * than declining — each of these five diffs the native answer against the
 * VM (assert_codegen), pinning the whitelist docs/named-loops.md's slice-3
 * as-landed note claims: a trivial single-level crossing, a genuine
 * multi-level one, the continue-to-name asymmetry, a Domain the escape must
 * JOIN (not cancel), a select arm, and the LIFO defer order — plus the
 * exact shape (a NAMED continue reached only through a further-nested loop
 * inside a `with Domain()`) that this slice PLANTED as a real
 * `assert(!state_drift)` abort while implementing (node_count_domain_loop_
 * escapes under-counted the escape because it stopped descending at the
 * intervening loop), so it stays pinned rather than merely fixed. */
static void
test_codegen_named_loop_async_admits(void)
{
    assert_codegen("named_loop_break_multilevel");
    assert_codegen("named_loop_continue_multilevel");
    assert_codegen("named_loop_domain_join");
    assert_codegen("named_loop_continue_crosses_domain_from_nested");
    assert_codegen("named_loop_select_arm");
}

/* DEC-63-5 / gitea #563 S6: a named break/continue whose target lies OUTSIDE
 * an intervening `coop` loop LOWERS natively — the jump charges the crossed
 * coop loop's reduction itself (lower_coop_crossing_charge; the emission is
 * pinned by test_codegen_coop_crossing_charges_budget). It declined from
 * gitea #63 slice 3 until S6. 0 on both backends (absolute). */
static void
test_codegen_named_loop_coop_crossing(void)
{
    assert_codegen_value("named_loop_coop_crossing", 0);
}

/* gitea #79 minimal lowering: the annotated `Array[T]` over `range(n)` shape
 * now desugars (front end) to a pre-allocated Array + an implicit Domain
 * spawn-loop + a synthesized per-iteration child, so BOTH backends lower it and
 * agree byte-for-byte. assert_codegen compiles, runs, and diffs native vs VM.
 */
static void
test_codegen_parallel_for_min(void)
{
    assert_codegen("parallel_for_min");
}

/* gitea #79 capture slice: a captured SCALAR (`bias`) becomes an extra
 * BY-VALUE param of the synthesized child, so a capturing body now lowers on
 * both backends too. assert_codegen compiles, runs, and diffs native vs VM.
 */
static void
test_codegen_parallel_for_capture_scalar(void)
{
    assert_codegen("parallel_for_capture_scalar");
}

/* gitea #79 capture slice: a captured ARRAY (`input`) crosses to the child BY
 * POINTER, uncopied — the array_fence lift and the native gate's CT_ARRAY
 * admission both key on the spawn's `pfor_spawn` marker, so they cover this
 * capture arg exactly as they cover `out`. assert_codegen compiles, runs, and
 * diffs native vs VM (and see codegen_parity_asan for the UAF/race class an
 * unsanitized run cannot see). */
static void
test_codegen_parallel_for_capture_array(void)
{
    assert_codegen("parallel_for_capture_array");
}

/* gitea #79 capture slice: BOTH capture kinds in the same body — a shared
 * array and a by-value scalar, each its own extra child param in
 * collect_pfor_captures's deterministic order. */
static void
test_codegen_parallel_for_capture_both(void)
{
    assert_codegen("parallel_for_capture_both");
}

/* gitea #79 capture slice: MULTIPLE captures at once (two scalars, an array,
 * and a `str` genuinely READ inside the body via `len(label)`) —
 * synthesize_pfor_child appends one param per capture and the desugar's
 * spawn-arg loop walks them in the same order. */
static void
test_codegen_parallel_for_capture_multi(void)
{
    assert_codegen("parallel_for_capture_multi");
}

/* gitea #79 capture slice: a captured FLOAT and a captured BOOL — the two
 * scalar kinds the other capture cases do not exercise (they only capture
 * `int`/`Array`/`str`). The bool gates a body-local `mut` variable through an
 * ordinary `if`/`else` STATEMENT (the tail itself stays a plain value read —
 * an `if`/`match` TAIL is a separate, not-yet-supported extension), so this
 * also pins a captured bool read inside a body branch. */
static void
test_codegen_parallel_for_capture_float_bool(void)
{
    assert_codegen("parallel_for_capture_float_bool");
}

/* gitea #79 capture slice: EXACTLY PFOR_MAX_CAPTURES (14) captures — the
 * synthesized child's 16-slot signature (`out`, `i`, 14 captures) fills
 * exactly, with no overflow. The checked-in boundary this project's own
 * "pinned" claims must have. */
static void
test_codegen_parallel_for_capture_boundary_14(void)
{
    assert_codegen("parallel_for_capture_boundary_14");
}

/* An unannotated result infers its Array from the tail and both backends
 * fill it. */
static void
test_codegen_parallel_for_inferred_result(void)
{
    assert_codegen_out("parallel_for_inferred_result", "16 5\n1.5 4\n");
}

/* A captured plain list, list of lists, dict, set and tuple, chunked and not:
 * native and VM agree. */
static void
test_codegen_parallel_for_capture_containers(void)
{
    assert_codegen("parallel_for_capture_containers");
}

/* A captured pure function value: native and VM agree. */
static void
test_codegen_parallel_for_capture_pure_func(void)
{
    assert_codegen("parallel_for_capture_pure_func");
}

/* The checker-group programs that read a captured list or take an inferred
 * result run on both backends, not only type-check (fx_pfor_pure_and_local_ok
 * is pinned in test_lang_parity: its body-local `() mutates -> None` lambda
 * does not lower natively, which is not a parallel-for matter). */
static void
test_codegen_parallel_for_checked_shapes_run(void)
{
    assert_codegen_in_group("typecheck",
                            "parallel_for_result_type_inferred_ok");
    assert_codegen_in_group("typecheck",
                            "parallel_for_outer_alias_read_only_ok");
    assert_codegen_in_group("typecheck",
                            "parallel_for_outer_alias_scalar_element_ok");
    assert_codegen_in_group("typecheck", "parallel_for_inner_copy_ok");
}

/* A struct and `self` captured by a parallel for body (copied in as spawn
 * arguments), one holding a Chan and a shared Dict, and two captured names
 * bound to one struct, unequal by identity in the body: native and VM agree. */
static void
test_codegen_parallel_for_capture_struct(void)
{
    assert_codegen_out("parallel_for_capture_struct", "16 14 6 4 9 3\n0 1\n");
}

/* gitea #79 N-D slice: the minimal row-yielding shape — `out: Tensor[F32, [n,
 * m]] = parallel for i in range(n): <row>` — lowers on both backends via the
 * ordinary multi-index store `out[i, j] = row[j]`. assert_codegen compiles,
 * runs, and diffs native vs VM. */
static void
test_codegen_parallel_for_nd_min(void)
{
    assert_codegen("parallel_for_nd_min");
}

/* gitea #79 N-D slice: a row-yielding body ALSO reading a captured array and a
 * captured scalar — the capture machinery is unchanged by the N-D slice, so
 * this exercises it together with the new row store. */
static void
test_codegen_parallel_for_nd_capture(void)
{
    assert_codegen("parallel_for_nd_capture");
}

/* gitea #445: a user local named `Array` / `Tensor` does not capture the
 * constructor a parallel for synthesises (the ident is pinned). */
static void
test_codegen_parallel_for_user_local_named_array_tensor(void)
{
    assert_codegen_value("parallel_for_user_local_named_array_tensor", 24);
}

/* FALLIBLE GENERATORS NATIVELY (FALLIBLE-GEN slice 2b): `-> yields T ! E` on
 * the C backend, where it declined wholesale before. Every case here carries
 * its FULL INTERLEAVED STDOUT into the compare, which is the only observable
 * separating a lazy pull from an eager collect — a shape that collects
 * eagerly natively while the VM streams it is a SILENT INTERLEAVING
 * DIVERGENCE, and no result value would show it.
 *
 * The seven shapes the VM admits as LAZY each get their own case (2a's
 * history had the per-shape unwrap bug TWICE): direct, keyword + omitted
 * default, method, delegation, break-and-reuse, an infinite generator under
 * break, and — in the C fixture below, since no lang case can carry a second
 * module — the module-dotted one. The EAGER List binding is here too, on both
 * its ok and its failing path, because eager is the DESIGNED behaviour there
 * and not a gap.
 *
 * The absolute half lives in test_lang_vm (gen_fallible_*): a parity case
 * passes when both backends are wrong alike. */
static void
test_codegen_gen_fallible_lazy_interleave(void)
{
    assert_codegen("gen_fallible_lazy_interleave");
}
static void
test_codegen_gen_fallible_ok_path(void)
{
    assert_codegen("gen_fallible_ok_path");
}
static void
test_codegen_gen_fallible_lazy_kwarg_default(void)
{
    assert_codegen("gen_fallible_lazy_kwarg_default");
}
static void
test_codegen_gen_fallible_lazy_method(void)
{
    assert_codegen("gen_fallible_lazy_method");
}
static void
test_codegen_gen_fallible_lazy_delegate(void)
{
    assert_codegen("gen_fallible_lazy_delegate");
}
static void
test_codegen_gen_fallible_delegate_defers(void)
{
    assert_codegen("gen_fallible_delegate_defers");
}
static void
test_codegen_gen_fallible_eager_bind(void)
{
    assert_codegen("gen_fallible_eager_bind");
}
static void
test_codegen_gen_fallible_eager_bind_fails(void)
{
    assert_codegen("gen_fallible_eager_bind_fails");
}
static void
test_codegen_gen_fallible_break_reuse(void)
{
    assert_codegen("gen_fallible_break_reuse");
}
static void
test_codegen_gen_fallible_infinite_break(void)
{
    assert_codegen("gen_fallible_infinite_break");
}
static void
test_codegen_gen_fallible_defer_streams(void)
{
    assert_codegen("gen_fallible_defer_streams");
}
static void
test_codegen_gen_fallible_nested_pull_in_step(void)
{
    assert_codegen("gen_fallible_nested_pull_in_step");
}
static void
test_codegen_gen_fallible_spawned_child_pull(void)
{
    assert_codegen("gen_fallible_spawned_child_pull");
}
static void
test_codegen_gen_fallible_listeu_task(void)
{
    assert_codegen("gen_fallible_listeu_task");
}
static void
test_codegen_gen_fallible_two_elem_types(void)
{
    assert_codegen("gen_fallible_two_elem_types");
}
/* THE TYPEDEF-NAME COLLISION, in its PRE-EXISTING shape. The `velo_cgeu_*`
 * dedup keyed on the velo TYPE while the emitted NAME goes through the token
 * table, which erases what the C representation erases — so two distinct
 * unions emitted one name twice and the C did not compile. Reproduced at
 * d8916323 with `int ! Bad` beside `char ! Bad`; the generator case above is
 * the same defect through the `List[T] ! E` widening this slice added, which
 * is why it is closed here rather than only recorded. */
static void
test_codegen_eu_typedef_name_collision(void)
{
    assert_codegen("eu_typedef_name_collision");
}

/* A MODULE-DOTTED lazy pull whose element type is a STRUCT: cross-module by
 * construction (the callee resolves through find_module_task, and only a real
 * second module exercises that), so it cannot be a lang case.
 *
 * The struct element is deliberate — a flat-int fixture would not exercise
 * the pull site's cross-module TYPE spelling (the step struct's element type
 * and the yielded value's C name are both module-mangled), the
 * cross-module-fixtures-must-be-type-complete lesson. The VM twin
 * (test_vm_gen_lazy_module_stream) carries the int stream and the laziness. */
static void
test_codegen_gen_lazy_module_dotted(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module lazy-generator fixture.\"\"\"\n"
        "struct Tick:\n"
        "    \"\"\"One emitted sample.\"\"\"\n"
        "    seq: int\n"
        "    load: float\n"
        "\n"
        "task base_scale() -> float:\n"
        "    \"\"\"THIS module's scale — the default must resolve HERE.\"\"\"\n"
        "    return 0.5\n"
        "\n"
        "task samples(n: int, scale: float = base_scale()) -> yields Tick:\n"
        "    \"\"\"n samples, the scale coming from THIS module's "
        "default.\"\"\"\n"
        "    for i in range(n):\n"
        "        print(\"p\", i)\n"
        "        yield Tick(i, scale * 2.0)\n";
    /* The MAIN module declares its OWN base_scale returning a poison
     * value: the review's Should-fix. A bare-literal default lowered
     * identically in either module, so the callee-module term (amod in
     * gen_lazy_args_ok / cg_gen_fill_params) shipped with ZERO coverage
     * — measured, neutering it to the caller's module left the whole
     * suite green while a colliding caller symbol DIVERGED natively
     * (3000 vs 303, the costliest class). With this collision the
     * neuter makes THIS case fail instead: a caller-module resolution
     * yields load 200.0 per tick and the sum explodes past 6. */
    static const char *const main_src =
        "\"\"\"Pull a module-dotted generator lazily, through an alias.\"\"\"\n"
        "import velo_genmod_lib as gm\n"
        "\n"
        "task base_scale() -> float:\n"
        "    \"\"\"The POISON twin — resolving the default here is the "
        "bug.\"\"\"\n"
        "    return 100.0\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"3 samples: 0+1+2 seq, each load 1.0 -> 3 + 3 = 6.\"\"\"\n"
        "    mut total: int = 0\n"
        "    for t in gm.samples(3):\n"
        "        print(\"c\", t.seq)\n"
        "        total += t.seq + int(t.load)\n"
        "    return total\n";

    /* The sibling module the import resolves to, beside the main in the cwd.
     * Its name is unique to this binary, so `ctest -j` shares no collision. */
    FILE *lib = fopen("velo_genmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_genmod", &loaded, &diag);
    (void)remove("velo_genmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "gen_lazy_module_dotted");
    velo_lang_loaded_free(&loaded);
}

/* SPAWNING a fallible child whose union ok half cannot cross the boundary
 * must DECLINE, not stop the emitter.
 *
 * The crossing emitter names the child's union through eu_cname_buf, whose
 * ok-half whitelist is int/float/bool/str/struct (gitea #107 widened the
 * last one — a boundary-copyable struct now crosses, so a PLAIN `-> P !
 * Bad` no longer belongs in THIS test; see the native_fallible_struct_*
 * codegen-parity cases for that shape's POSITIVE pin), and when it cannot
 * name the ok half at all it `cg_fail`s — an emitter ERROR, which kills the
 * whole program, where a decline would simply box the task. The refusal
 * therefore belongs at the spawn SITE.
 *
 * A required decline cannot live in examples_lower_natively (every example
 * must LOWER), so this is a unit test. It runs the shape twice: a `-> P !
 * Bad` child whose struct ok half carries a Socket field — NOT boundary-
 * copyable (struct_decl_boundary_copyable bails on a Socket/File member the
 * same as it does on an `@extern` handle), so it stays declined post-#107
 * exactly as a NON-copyable struct result already does outside an error
 * union. It must be a clean `--why-not-native` decline. (A spawned fallible
 * GENERATOR's `List[int] ! Bad` result crosses since gitea #948: the
 * conv_spawn_fallible_generator case is its positive pin.) */
static void
assert_spawn_eu_declines(const char *src, const char *what)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lexer_run(src, strlen(src), &toks), what);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, velo_parse(&toks, &prog, NULL),
                                  what);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, velo_lang_typecheck(prog, NULL),
                                  what);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, &diag);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc, what);
    /* The MESSAGE is the point, not merely the refusal: the emitter's own
     * cg_fail also returns non-SUCCESS, so a test that only checked the code
     * would pass with the gate arm deleted. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "natively compile"),
                                 diag.msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

static void
test_codegen_spawn_fallible_eu_declines(void)
{
    static const char *const struct_ok =
        "\"\"\"m\"\"\"\n"
        "error struct Bad:\n    why: str\n"
        "struct P:\n    s: Socket\n"
        "task mk(n: int) -> P ! Bad:\n"
        "    \"\"\"d\"\"\"\n"
        "    if n < 0:\n        fail Bad(\"neg\")\n"
        "    conn = listen(n)\n"
        "    match conn:\n"
        "        case IoError(path, code):\n            fail Bad(\"io\")\n"
        "        case s:\n            return P(s)\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    with Domain() as d:\n"
        "        _ = spawn mk(4) inside d\n"
        "    return 5\n";
    assert_spawn_eu_declines(struct_ok, "a spawned `-> P ! Bad` child");
}

/* A MODULE-DOTTED FALLIBLE pull (`for v in gm.stream(n)!`) — cross-module by
 * construction (the callee resolves through find_module_task, and only a real
 * second module exercises that), so it cannot be a lang case. The dotted
 * shape is the one whose classifier reads a call's ATTR callee, and it must
 * still find the CALL under the `!` the pull site wraps it in.
 *
 * The error struct is declared in the LIBRARY module and matched through the
 * import in main, so the propagate path spells a cross-module cgproto tag
 * too — a flat fixture with a local error would not exercise it (the
 * cross-module-fixtures-must-be-type-complete lesson). */
static void
test_codegen_gen_fallible_module_dotted(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module FALLIBLE-generator fixture.\"\"\"\n"
        "error struct Drained:\n"
        "    \"\"\"The source ran past what it can serve.\"\"\"\n"
        "    at: int\n"
        "\n"
        "task stream(n: int) -> yields int ! Drained:\n"
        "    \"\"\"n samples, failing the ITERATION at 3.\"\"\"\n"
        "    for i in range(n):\n"
        "        if i == 3:\n"
        "            fail Drained(i)\n"
        "        print(\"p\", i)\n"
        "        yield i\n";
    static const char *const main_src =
        "\"\"\"Pull a module-dotted FALLIBLE generator lazily, via an "
        "alias.\"\"\"\n"
        "import velo_fgenmod_lib as gm\n"
        "\n"
        "task consume() -> int ! gm.Drained:\n"
        "    \"\"\"0 + 1 + 2 arrive before the failure does.\"\"\"\n"
        "    mut total: int = 0\n"
        "    for v in gm.stream(5)!:\n"
        "        print(\"c\", v)\n"
        "        total += v\n"
        "    return total\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"The p/c interleaving is the pin; 3 is the failing "
        "index.\"\"\"\n"
        "    match consume():\n"
        "        case gm.Drained(at):\n"
        "            print(\"caught\", at)\n"
        "            return 7\n"
        "        case t:\n"
        "            return t\n";

    /* The sibling module the import resolves to, beside the main in the cwd.
     * Its name is unique to this binary, so `ctest -j` shares no collision. */
    FILE *lib = fopen("velo_fgenmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_fgenmod", &loaded, &diag);
    (void)remove("velo_fgenmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "gen_fallible_module_dotted");
    velo_lang_loaded_free(&loaded);
}

/* The error-model slice-1 surface (docs/lang/error-model.md): unions,
 * fail, `!` at each root position, defer/errdefer order, match dispatch —
 * VM-vs-C parity incl. the print streams. Absolute VM pins live in
 * test_lang_vm (a parity case passes when both backends are wrong alike). */
static void
test_codegen_eu_ok_path(void)
{
    assert_codegen("eu_ok_path");
}
static void
test_codegen_eu_error_path(void)
{
    assert_codegen("eu_error_path");
}
/* The builtin error path end to end on BOTH backends: `!` propagates
 * open()'s IoError out of a fallible helper, the caller matches it. The
 * absolute VALUE (path + 1403) is pinned by test_vm_open_missing_ioerror;
 * this pins that native agrees. */
static void
test_codegen_open_missing_error_path(void)
{
    assert_codegen("open_missing_error_path");
}
/* The same path with the fallible open in an IMPORTED module: the ambient
 * IoError is born in the helper's module, and both backends must still
 * resolve it (the derived-arm visibility rule). Parity here + the
 * absolute VM pin test_vm_open_ioerror_cross_module together pin both
 * backends; a single-file case cannot reach this decl placement. */
static void
test_codegen_open_ioerror_cross_module(void)
{
    const char *lib_src = "\"\"\"m\"\"\"\n\n"
                          "task fetch(p: str) -> int ! IoError:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    f: File = open(p) !\n"
                          "    close(f)\n"
                          "    return 7\n";
    const char *main_src = "\"\"\"m\"\"\"\n\n"
                           "from velo_iomod_lib import fetch\n\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    match fetch(\"no_such_dir_velo/x.txt\"):\n"
                           "        case IoError(path, code):\n"
                           "            return code\n"
                           "        case n:\n"
                           "            return n\n";
    FILE *lib = fopen("velo_iomod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_iomod", &loaded, &diag);
    (void)remove("velo_iomod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "open_ioerror_cross_module");
    velo_lang_loaded_free(&loaded);
}
/* A PARK inside an error-union match ARM lowers natively (the async match
 * goto machine gained the eu subject): the ok capture / the error's field
 * captures are ordinary collected locals, so they persist ACROSS the park
 * (v is read after the sleep). Absolute value pinned by
 * test_vm_eu_match_park_in_ok_arm; these pin that native agrees on both
 * the ok and the error routes. */
static void
test_codegen_eu_match_park_in_arm(void)
{
    assert_codegen("eu_match_park_in_ok_arm");
    assert_codegen("eu_match_park_in_err_arm");
}
/* The fallible-socket error path end to end on BOTH backends: `!`
 * propagates connect()'s IoError out of a fallible helper (park-free —
 * the error route never reaches a socket op), the caller matches it and
 * checks the path. The absolute VALUE is pinned by
 * test_vm_connect_missing_ioerror; this pins that native agrees. */
static void
test_codegen_sock_connect_missing_error_path(void)
{
    assert_codegen("sock_connect_missing_error_path");
}
/* The oversized-address fault split + the RENDERED-port parity: the
 * first diffs the fault outcome across backends (a backend wrapping it
 * as a value would diverge — the VM once did, review find); the second
 * pins velo_cgstr_from_i64's digits against the VM's %lld rendering via
 * a dup-bind on 18126 (the VM absolute, on an ephemeral port, pins the value;
 * this pins that native RENDERS the same). POSIX sockets — the cases skip on
 * Windows with the rest of the socket corpus. */
static void
test_codegen_sock_path_too_long_faults(void)
{
    assert_codegen("sock_path_too_long_faults_native");
}
static void
test_codegen_listen_tcp_rendered_path(void)
{
    assert_codegen("listen_tcp_rendered_path_parity");
}
/* The conversion family's parity: `!` propagates float(s)'s ValueError
 * out of a fallible helper; ok + error routes, text checked. The absolute
 * VALUES are pinned in test_lang_vm. */
static void
test_codegen_float_parse_error_path(void)
{
    assert_codegen("float_parse_error_path");
    /* the native twin of the VM overflow absolute */
    assert_codegen("int_overflow_error_path");
}
/* The ambient ValueError born in an IMPORTED module, natively (the
 * derived-arm rule; the IoError cross-module twin — pinned on BOTH
 * backends per the template). */
static void
test_codegen_valueerror_cross_module(void)
{
    const char *lib_src = "\"\"\"m\"\"\"\n\n"
                          "task parse(s: str) -> int ! ValueError:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    n: int = int(s) !\n"
                          "    return n\n";
    const char *main_src = "\"\"\"m\"\"\"\n\n"
                           "from velo_convmod_lib import parse\n\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    mut s: str = \"z\"\n"
                           "    s = s + \"9\"\n"
                           "    match parse(s):\n"
                           "        case ValueError(t, code):\n"
                           "            return code\n"
                           "        case n:\n"
                           "            return n\n";
    FILE *lib = fopen("velo_convmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_convmod", &loaded, &diag);
    (void)remove("velo_convmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "valueerror_cross_module");
    velo_lang_loaded_free(&loaded);
}
/* Fallible spawn + await (misfit #3 slice 1): the union crosses the
 * boundary on BOTH backends — the error value with fields INTACT (path
 * checked), the ok half plainly, a str ok half via the region dup, a
 * child's `fail` through the task-context store, and a FAULTING fallible
 * child still crash-propagates (both print the fault outcome — a backend
 * that wrapped the fault as a value would diff). The absolute VALUE is
 * pinned by test_vm_fallible_spawn_value. */
static void
test_codegen_fallible_spawn(void)
{
    assert_codegen("fallible_spawn_err_path");
    assert_codegen("fallible_spawn_ok_path");
    assert_codegen("fallible_spawn_fail_path");
    assert_codegen("fallible_spawn_str_ok");
    assert_codegen("fallible_spawn_crash_propagates");
    /* review B2: a fallible child's armed defers leaked into the NEXT
     * task's emission (main ran the child's defer body against its own
     * same-named local — silent divergence). */
    assert_codegen("fallible_spawn_fail_defer");
}
/* Slice 2: the select capture of a FALLIBLE future lowers natively — the
 * union arrives {value, region} through the shared read, the arm matches
 * it. This deliberately FLIPS the slice-1 decline baseline; the VM
 * absolute (test_vm_select_union_future) pins the value. */
/* S2's pin (the select-capture NAME-CONSISTENCY probe): a name reused
 * across two selects at DIFFERENT element types (a fallible union, then an
 * int) declined -- the emitter declared one field per name, and the second
 * select's read emitted non-compiling C when the probe's stale {CT_INT} arm
 * let it through. Since gitea #800 the frame keeps one member per identity
 * and each capture writes its own (the select capture's park_dest), so it
 * LOWERS, absolute: Boom(2)'s 2 + 40. The SAME-type reuse (a str let + a
 * str capture) is select_capture_name_shared_str. */
static void
test_codegen_select_name_reuse_lowers(void)
{
    assert_codegen_value("retype_async_select_union_then_int", 42);
}
static void
test_codegen_select_union_future(void)
{
    assert_codegen("select_union_future");
    assert_codegen("select_capture_name_shared_str");
    /* the strings-forcing teeth: an ambient error struct's str field with
     * NO string expression in the program (reverting the errunions →
     * strings hunk fails this case's C compile). */
    assert_codegen("eu_ambient_no_string");
}
/* Block-scoped defer (misfit #2 slice 1): print-order teeth for the
 * block-exit / LIFO / per-iteration / break-edge / errdefer-skip
 * semantics on BOTH backends. */
static void
test_codegen_block_defer_order(void)
{
    assert_codegen("block_defer_order");
    assert_codegen("block_defer_all_contexts");
    assert_codegen("block_defer_domain_select");
    assert_codegen("block_defer_async_contexts");
    assert_codegen("gen_defer_order");
    /* the re-desugar's LIFO order pinned through the FILE BYTES (the
     * user defer writes through the still-open handle) */
    assert_codegen("with_defer_order");
    assert_codegen_out("with_inside_defer_body", "1\n2\n");
    /* gitea #740: a hand-written defer in a nested block of a defer body */
    assert_codegen_out("nested_defer_in_defer_body",
                       "1\n4\n2\n5\n6\n7\n3\n9\n");
    (void)remove("velo_wid.txt");
    /* the old VM-only eu_withfile_bang shape, now native (the residue
     * died with the re-desugar) */
    assert_codegen("eu_withfile_bang_native");
    /* the review-Blocker shapes: a bare return via the ORDINARY lowering
     * inside a generator must emit armed defers (lazy + eager + the
     * with-close whose flush the read-back asserts) */
    assert_codegen("gen_return_defer_order");
    assert_codegen("gen_return_with_close");
}
/* Slice 2: the heterogeneous tuple's native lowering, pinned by the full
 * parity harness (compile + run the generated C, diff against the VM). */
static void
test_codegen_tuple_hetero_native(void)
{
    assert_codegen("native_tuple_hetero");
}

static void
test_codegen_tuple_match_native(void)
{
    assert_codegen("native_tuple_match");
}

/* gitea #835: an or-pattern at a tuple position, a struct field or a list
 * element lowers natively (sync and goto-shaped list arms); the VM's value is
 * pinned absolutely beside the parity. */
static void
test_codegen_or_pattern_positions_native(void)
{
    assert_codegen_value("or_pattern_tuple_position", 11191);
    assert_codegen_value("or_pattern_struct_field", 224460);
    assert_codegen_value("or_pattern_list_element", 260460);
    assert_codegen_value("or_pattern_list_element_parking", 260460);
    assert_codegen_value("or_pattern_total_wildcard_alt", 877);
}

/* gitea #1011: or-patterns of struct alternatives binding nothing, over a
 * sum, a protocol (sync and goto-shaped) and a concrete struct subject, at a
 * struct-valued field, and folded per alternative in a generic clone. The VM
 * value is pinned beside the parity. At a tuple position the VM runs it and
 * native declines (a struct pattern there does not lower at all yet). */
static void
test_codegen_or_pattern_structs_native(void)
{
    assert_codegen_value("or_pattern_struct_sum", 11226);
    assert_codegen_value("or_pattern_struct_protocol", 1132313);
    assert_codegen_value("or_pattern_struct_concrete", 11221323);
    assert_codegen_value("or_pattern_struct_generic_clone", 1213);
    assert_codegen_gate_declines("or_pattern_struct_tuple_position", 123);
}

/* gitea #1010: or-pattern alternatives that bind (the same names at the
 * same types) store from whichever alternative matched: tuple alternatives
 * at the top level and nested, a guard and lambdas (guard and body) reading
 * the binding, struct alternatives over a sum, a concrete struct and at a
 * struct field, a protocol subject in a parking task, and the arm in a
 * method, a loop, a nested match and a Domain body. VM value pinned. */
static void
test_codegen_or_pattern_binds_native(void)
{
    assert_codegen_value("or_pattern_bind_tuple", 986761);
    assert_codegen_value("or_pattern_bind_struct", 876543);
    assert_codegen_value("or_pattern_bind_parking", 473);
    assert_codegen_value("or_pattern_bind_contexts", 6435);
}

/* gitea #1015: shapes the VM ran and native declined now lower: a top-level
 * or of tuple alternatives over a homogeneous tuple, a match over a tuple
 * subject in a parking task, and a str literal at a struct field. VM value
 * pinned. */
static void
test_codegen_match_native_leftovers(void)
{
    assert_codegen_value("or_pattern_homogeneous_tuple", 1331);
    assert_codegen_value("match_tuple_subject_parking", 7252);
    assert_codegen_value("match_struct_str_field", 1716);
    assert_codegen_value("match_nested_tuple_cells", 3177);
    assert_codegen_value("match_nested_uniform_tuple", 86617133);
    assert_codegen_value("match_struct_at_tuple_position", 1321275405LL);
    assert_codegen_value("match_struct_at_tuple_position_or_protocol",
                         860561055LL);
    assert_codegen_value("match_parking_concrete_struct_subject", 9850094);
}

static void
test_codegen_tuple_reassign_native(void)
{
    assert_codegen("native_tuple_reassign");
}

static void
test_codegen_eu_reassign_native(void)
{
    assert_codegen("native_eu_reassign");
}

static void
test_codegen_tuple_protocol_ret_native(void)
{
    assert_codegen("native_tuple_protocol_ret");
}

static void
test_codegen_tuple_spawn_await_native(void)
{
    assert_codegen("native_tuple_spawn_await");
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
    RUN_TEST(test_codegen_native_while_continue);
    RUN_TEST(test_codegen_native_range_value);
    RUN_TEST(test_codegen_native_range_index_oob_faults);
    RUN_TEST(test_codegen_native_set_ops);
    RUN_TEST(test_codegen_native_set_add_dedup);
    RUN_TEST(test_codegen_native_dict_ops);
    RUN_TEST(test_codegen_native_dict_empty_seed);
    RUN_TEST(test_codegen_native_dict_missing_key_faults);
    RUN_TEST(test_codegen_native_dict_aug_missing_faults);
    RUN_TEST(test_codegen_native_dict_ii_index_assign);
    RUN_TEST(test_codegen_native_method_uses_math);
    RUN_TEST(test_codegen_emit_wrapper_fanout);
    RUN_TEST(test_codegen_emit_arg_order);
    RUN_TEST(test_codegen_native_method_uses_range);
    RUN_TEST(test_codegen_native_match_struct);
    RUN_TEST(test_codegen_native_sum_dispatch);
    RUN_TEST(test_codegen_native_sum_local);
    RUN_TEST(test_codegen_native_sum_reassign);
    RUN_TEST(test_codegen_native_match_any_local);
    RUN_TEST(test_codegen_native_match_struct_literal);
    RUN_TEST(test_codegen_native_match_int);
    RUN_TEST(test_codegen_native_match_dict);
    RUN_TEST(test_codegen_native_match_map_empty);
    RUN_TEST(test_codegen_native_match_map_literal);
    RUN_TEST(test_codegen_native_match_dict_ii);
    RUN_TEST(test_codegen_native_match_list);
    RUN_TEST(test_codegen_native_match_seq_guard);
    RUN_TEST(test_codegen_native_match_seq_literal);
    RUN_TEST(test_codegen_native_match_seq_typed_literal);
    RUN_TEST(test_codegen_native_match_fallthrough);
    RUN_TEST(test_codegen_native_match_break_in_arm);
    RUN_TEST(test_codegen_native_enum_match);
    RUN_TEST(test_codegen_enum_method_basic);
    RUN_TEST(test_codegen_enum_method_flags_composite);
    RUN_TEST(test_codegen_enum_method_inferred_return);
    RUN_TEST(test_codegen_native_attr_store_index_const);
    RUN_TEST(test_codegen_native_attr_store_index_dict);
    RUN_TEST(test_codegen_native_attr_store_index_side_effect);
    RUN_TEST(test_codegen_native_attr_store_index_augassign_side_effect);
    RUN_TEST(test_codegen_native_attr_store_index_negative);
    RUN_TEST(test_codegen_native_attr_store_index_nested_attr);
    RUN_TEST(test_codegen_native_attr_store_index_nested_attr_side_effect);
    RUN_TEST(
        test_codegen_native_attr_store_index_nested_attr_augassign_side_effect);
    RUN_TEST(test_codegen_native_attr_store_index_dict_int);
    RUN_TEST(test_codegen_native_attr_store_index_dict_struct_key);
    RUN_TEST(test_codegen_struct_key_none);
    RUN_TEST(test_codegen_native_attr_store_index_oob_faults);
    RUN_TEST(test_codegen_native_sum_list_for_index);
    RUN_TEST(test_codegen_native_sum_list_append);
    RUN_TEST(test_codegen_native_sum_list_none_elem);
    RUN_TEST(test_codegen_native_sum_print);
    RUN_TEST(test_codegen_native_sum_list_print);
    RUN_TEST(test_codegen_native_sum_list_comprehension);
    RUN_TEST(test_codegen_render_desc_tuple_wide_long_name);
    RUN_TEST(test_codegen_render_desc_sum_many_variants);
    RUN_TEST(test_codegen_render_tuple_enum_width);
    RUN_TEST(test_codegen_render_tuple_record_unaligned);
    RUN_TEST(test_codegen_render_nested_str_escapes);
    RUN_TEST(test_codegen_render_fault_stops_walk);
    RUN_TEST(test_codegen_native_sum_list_slice);
    RUN_TEST(test_codegen_native_sum_list_pop_matched);
    RUN_TEST(test_codegen_native_protocol_list_dispatch);
    RUN_TEST(test_codegen_native_protocol_list_struct_field);
    RUN_TEST(test_codegen_native_protocol_list_param);
    RUN_TEST(test_codegen_native_protocol_list_local_indexed_dispatch);
    RUN_TEST(test_codegen_native_protocol_list_none_elem_dispatch_faults);
    RUN_TEST(test_codegen_native_sum_print_str_method);
    RUN_TEST(test_codegen_native_sum_dict_none_literal);
    RUN_TEST(test_codegen_native_sum_dict_none_assign);
    RUN_TEST(test_codegen_native_struct_list_none_element);
    RUN_TEST(test_codegen_native_sum_list_spawn_arg);
    RUN_TEST(test_codegen_native_sum_dict_spawn_arg);
    RUN_TEST(test_codegen_spawn_generic_implementor_result);
    RUN_TEST(test_codegen_spawn_generic_sum_variant_result);
    RUN_TEST(test_codegen_chan_generic_implementor_elem);
    RUN_TEST(test_codegen_native_sum_dict_await_result);
    RUN_TEST(test_codegen_native_sum_dict_int_key_spawn_arg);
    RUN_TEST(test_codegen_native_sum_dict_cycle_spawn_arg);
    RUN_TEST(test_codegen_native_sum_dict_cycle_await_result);
    RUN_TEST(test_codegen_native_sum_noncopyable_sync_return);
    RUN_TEST(test_codegen_native_sum_dict_chan_send);
    RUN_TEST(test_codegen_native_sum_dict_lambda_capture);
    RUN_TEST(test_codegen_native_sum_dict_shared_spawn_arg);
    RUN_TEST(test_codegen_native_sum_list_await_result);
    RUN_TEST(test_codegen_native_sum_list_chan_boundary);
    RUN_TEST(test_codegen_native_protocol_list_spawn_arg);
    RUN_TEST(test_codegen_native_sum_list_struct_field_spawn_arg);
    RUN_TEST(test_codegen_native_sum_list_struct_field_await_result);
    RUN_TEST(test_codegen_declines_sum_dict_spawn_arg);
    RUN_TEST(test_codegen_declines_sum_dict_await_result);
    RUN_TEST(test_codegen_declines_sum_list_select_capture);
    RUN_TEST(test_codegen_native_sum_list_domain_park);
    RUN_TEST(test_codegen_native_sum_list_async_for_sleep);
    RUN_TEST(test_codegen_native_sum_list_coop_for_sleep);
    RUN_TEST(test_codegen_native_sum_list_generator);
    RUN_TEST(test_codegen_native_sum_list_none_async_for);
    RUN_TEST(test_codegen_native_sum_list_spawn_await_holds_list);
    RUN_TEST(test_codegen_native_sum_dict_int_literal);
    RUN_TEST(test_codegen_native_sum_dict_int_assign);
    RUN_TEST(test_codegen_native_sum_tuple_shape_int);
    RUN_TEST(test_codegen_native_sum_tuple_shape_int_none);
    RUN_TEST(test_codegen_native_sum_tuple_two_distinct_shapes);
    RUN_TEST(test_codegen_native_sum_tuple_shape_shape);
    RUN_TEST(test_codegen_native_sum_list_struct_field);
    RUN_TEST(test_codegen_native_closures);
    RUN_TEST(test_codegen_native_closure_helper_order);
    RUN_TEST(test_codegen_native_lambda_capture_plan);
    RUN_TEST(test_codegen_native_closure_registry_past_64);
    RUN_TEST(test_codegen_function_values_typed_abi_params_returns);
    RUN_TEST(test_codegen_function_values_typed_captures);
    RUN_TEST(test_codegen_function_values_task_values_and_nesting);
    RUN_TEST(test_codegen_function_values_named_declines);
    RUN_TEST(test_codegen_function_values_identity_and_fields);
    RUN_TEST(test_codegen_function_values_slot_rule_declines);
    RUN_TEST(test_codegen_function_values_parking);
    RUN_TEST(test_codegen_function_values_record_slots);
    RUN_TEST(test_codegen_function_values_checker_holes);
    RUN_TEST(test_codegen_function_values_record_declines);
    RUN_TEST(test_codegen_function_values_crossing);
    RUN_TEST(test_codegen_native_dict_key_iteration);
    RUN_TEST(test_codegen_native_varargs_kwargs);
    RUN_TEST(test_codegen_native_varargs_typed);
    RUN_TEST(test_codegen_native_kwargs_typed);
    RUN_TEST(test_codegen_native_print_hoisted_call);
    RUN_TEST(test_codegen_native_default_and_keyword_args);
    RUN_TEST(test_codegen_struct_field_defaults);
    RUN_TEST(test_codegen_struct_field_default_cross_module);
    RUN_TEST(test_codegen_reflected_in_cross_module);
    RUN_TEST(test_codegen_imported_generic_on_main_type);
    RUN_TEST(test_codegen_valuetask_module_in_async);
    RUN_TEST(test_codegen_one_line_suites);
    RUN_TEST(test_codegen_str_classification);
    RUN_TEST(test_codegen_char_classification);
    RUN_TEST(test_codegen_char_only_classification);
    RUN_TEST(test_codegen_char_only_print);
    RUN_TEST(test_codegen_native_write_file_roundtrip);
    RUN_TEST(test_codegen_native_write_faulting_arg_does_not_crash);
    RUN_TEST(test_codegen_native_close_faulting_arg_does_not_crash);
    RUN_TEST(test_codegen_native_open_faulting_arg_does_not_crash);
    RUN_TEST(test_codegen_native_print_file_containers);
    RUN_TEST(test_codegen_native_read_stdin_lines);
    RUN_TEST(test_codegen_native_print_scalars);
    RUN_TEST(test_codegen_native_print_loop);
    RUN_TEST(test_codegen_native_print_containers);
    RUN_TEST(test_codegen_native_print_nested_struct);
    RUN_TEST(test_codegen_native_print_null_struct);
    RUN_TEST(test_codegen_native_str_struct);
    RUN_TEST(test_codegen_native_list_of_structs);
    RUN_TEST(test_codegen_native_nested_list);
    RUN_TEST(test_codegen_native_dict_of_lists);
    RUN_TEST(test_codegen_native_list_of_bools_and_enums);
    RUN_TEST(test_codegen_native_list_of_strings);
    RUN_TEST(test_codegen_native_list_float);
    RUN_TEST(test_codegen_native_list_float_iter);
    RUN_TEST(test_codegen_native_list_float_widen);
    RUN_TEST(test_codegen_native_list_float_mutate);
    RUN_TEST(test_codegen_native_dict_ii_float);
    RUN_TEST(test_codegen_native_dict_si_float);
    RUN_TEST(test_codegen_native_dict_si_float_mutate);
    RUN_TEST(test_codegen_native_list_float_comp);
    RUN_TEST(test_codegen_native_dict_ii_float_comp);
    RUN_TEST(test_codegen_native_void_helper);
    RUN_TEST(test_codegen_native_void_main);
    RUN_TEST(test_codegen_native_async_void_entry);
    RUN_TEST(test_codegen_native_generic_task_identity);
    RUN_TEST(test_codegen_native_generic_task_container);
    RUN_TEST(test_codegen_native_generic_task_multi);
    RUN_TEST(test_codegen_native_generic_task_multi_struct);
    RUN_TEST(test_codegen_native_generic_task_multi_container);
    RUN_TEST(test_codegen_native_generic_default_widen_per_instantiation);
    RUN_TEST(test_codegen_native_generic_struct);
    RUN_TEST(test_codegen_native_generic_struct_of_struct);
    RUN_TEST(test_codegen_native_generic_struct_multi);
    RUN_TEST(test_codegen_native_generic_struct_multi_two_params);
    RUN_TEST(test_codegen_native_generic_struct_multi_render);
    RUN_TEST(test_codegen_native_generic_struct_methods_multi);
    RUN_TEST(test_codegen_native_generic_struct_kinds);
    RUN_TEST(test_codegen_native_fieldless_struct);
    RUN_TEST(test_codegen_native_protocol_dispatch);
    RUN_TEST(test_codegen_native_protocol_method_arg);
    RUN_TEST(test_codegen_native_method_protocol_param);
    RUN_TEST(test_codegen_native_struct_method);
    RUN_TEST(test_codegen_native_struct_method_mutate);
    RUN_TEST(test_codegen_native_struct_method_calls_method);
    RUN_TEST(test_codegen_native_list_comprehension);
    RUN_TEST(test_codegen_native_comprehension_var_scoped);
    RUN_TEST(test_codegen_native_set_comprehension);
    RUN_TEST(test_codegen_native_dict_comprehension);
    RUN_TEST(test_codegen_native_nullable_struct_list);
    RUN_TEST(test_codegen_native_field_of_none_faults);
    RUN_TEST(test_codegen_native_list_len);
    RUN_TEST(test_codegen_native_list_index);
    RUN_TEST(test_codegen_native_list_index_oob_faults);
    RUN_TEST(test_codegen_native_print_faulting_arg_writes_nothing);
    RUN_TEST(test_codegen_native_print_faulting_middle_arg_writes_nothing);
    RUN_TEST(test_codegen_native_print_faulting_call_arg_writes_nothing);
    RUN_TEST(test_codegen_native_print_faulting_arg_in_domain_writes_nothing);
#if !defined(_WIN32)
    RUN_TEST(test_codegen_native_write_dev_full_faults);
    RUN_TEST(test_codegen_native_print_file_dev_full_faults);
    RUN_TEST(test_codegen_native_read_dir_faults);
#endif
    RUN_TEST(test_codegen_native_list_for_sum);
    RUN_TEST(test_codegen_native_unannotated_call);
    RUN_TEST(test_codegen_native_unannotated_recursion);
    RUN_TEST(test_codegen_native_unannotated_list_return);
    RUN_TEST(test_codegen_native_power);
    RUN_TEST(test_codegen_native_float_pow);
    RUN_TEST(test_codegen_native_float_floordiv);
    RUN_TEST(test_codegen_native_float_floordiv_zero_faults);
    RUN_TEST(test_codegen_native_float_mul_add_unfused);
    RUN_TEST(test_codegen_native_empty_list);
    RUN_TEST(test_codegen_mixed_list_rejected);
    RUN_TEST(test_codegen_native_power_neg_exp_faults);
    RUN_TEST(test_codegen_native_bitwise);
    RUN_TEST(test_codegen_native_bitwise_bool);
    RUN_TEST(test_codegen_native_floordiv_bool_zero_faults);
    RUN_TEST(test_codegen_native_index_by_bool);
    RUN_TEST(test_codegen_native_shifts);
    RUN_TEST(test_codegen_native_shift_out_of_range_faults);
    RUN_TEST(test_codegen_native_concurrency);
    RUN_TEST(test_codegen_native_void_spawn);
    RUN_TEST(test_codegen_fault_bare_spawn_propagates);
    RUN_TEST(test_codegen_fault_parallel_for_body_propagates);
    RUN_TEST(test_codegen_fault_escape_edge_wins);
    RUN_TEST(test_codegen_fault_nested_domain_propagates);
    RUN_TEST(test_codegen_fault_unawaited_typed_fail_stays_value);
    RUN_TEST(test_codegen_native_contained_fault_siblings_complete);
    RUN_TEST(test_codegen_native_contained_fault_awaited_raises);
    RUN_TEST(test_codegen_native_contained_fault_nested_plain_inner);
    RUN_TEST(test_codegen_native_contained_fault_nested_isolated_inner);
    RUN_TEST(test_codegen_native_domain_cancel_isolated);
    RUN_TEST(test_codegen_native_domain_deadline_cancels_isolated);
    RUN_TEST(test_codegen_native_contained_fault_socket_closed_once);
    RUN_TEST(test_codegen_generic_joint_vs_type_named_generic);
    RUN_TEST(test_codegen_generic_nesting_joint_not_forgeable);
    RUN_TEST(test_codegen_mangle_tokens_not_forgeable);
    RUN_TEST(test_codegen_for_temp_names_survive_a_long_base);
    RUN_TEST(test_codegen_nested_generic_specializations_stay_distinct);
    RUN_TEST(test_codegen_builtin_element_types_share_one_specialization);
    RUN_TEST(test_codegen_generic_struct_field_over_typevar);
    RUN_TEST(test_codegen_generic_struct_field_nested_twice);
    RUN_TEST(test_codegen_generic_struct_self_referential);
    RUN_TEST(test_codegen_protocol_dispatch_by_signature_not_name);
    RUN_TEST(test_codegen_derive_iter);
    RUN_TEST(test_codegen_derive_iter_mixed_edges);
    RUN_TEST(test_codegen_derive_iter_graph);
    RUN_TEST(test_codegen_id_builtin);
    RUN_TEST(test_codegen_derive_iter_bfs);
    RUN_TEST(test_codegen_edges_selection);
    RUN_TEST(test_codegen_rebind_linear);
    RUN_TEST(test_codegen_rebind_loopvar);
    RUN_TEST(test_codegen_rebind_branch_local);
    RUN_TEST(test_codegen_rebind_param);
    RUN_TEST(test_codegen_rebind_self_ref);
    RUN_TEST(test_codegen_rebind_sum_scalar);
    RUN_TEST(test_codegen_rebind_loop_no_top_use);
    RUN_TEST(test_codegen_match_capture_shadow_param);
    RUN_TEST(test_codegen_match_capture_shadow_method);
    RUN_TEST(test_codegen_match_capture_shadow_nested);
    RUN_TEST(test_codegen_match_capture_shadow_loop);
    RUN_TEST(test_codegen_match_capture_outer_read_after);
    RUN_TEST(test_codegen_match_capture_same_type);
    RUN_TEST(test_codegen_match_capture_total_single_arm_rebind);
    RUN_TEST(test_codegen_match_capture_total_wildcard_then_rebind);
    RUN_TEST(test_codegen_match_capture_async_shadow_param);
    RUN_TEST(test_codegen_match_capture_async_shadow_domain);
    RUN_TEST(test_codegen_match_capture_async_shadow_loop);
    RUN_TEST(test_codegen_match_capture_async_shadow_nested);
    RUN_TEST(test_codegen_match_capture_async_outer_read_after);
    RUN_TEST(test_codegen_match_capture_async_same_type);
    RUN_TEST(test_codegen_match_diverting_arm_rebind_excluded_from_fold);
    RUN_TEST(test_codegen_list_pop_methods);
    RUN_TEST(test_codegen_set_remove_methods);
    RUN_TEST(test_codegen_list_pop_empty_faults);
    RUN_TEST(test_codegen_void_helper_entry_guard);
    RUN_TEST(test_codegen_token_list_roundtrip);
    RUN_TEST(test_codegen_read_whole_file);
    RUN_TEST(test_codegen_read_stdin_eof);
    RUN_TEST(test_codegen_void_method_call);
    RUN_TEST(test_codegen_multiline_literals);
    RUN_TEST(test_codegen_trailing_commas);
    RUN_TEST(test_codegen_const_named_like_builtin);
    RUN_TEST(test_codegen_const_aggregates);
    RUN_TEST(test_codegen_match_on_strings);
    RUN_TEST(test_codegen_readline_native);
    RUN_TEST(test_codegen_readline_keeps_newline_native);
    RUN_TEST(test_codegen_iter_file_lines_native);
    RUN_TEST(test_codegen_iter_file_crlf_native);
    RUN_TEST(test_codegen_iter_file_blank_line_native);
    /* Linux-only: the failing read is /proc/self/mem's. */
#if defined(__linux__)
    RUN_TEST(test_codegen_iter_file_read_error_faults_native);
#endif
    RUN_TEST(test_codegen_generator_tasks);
    RUN_TEST(test_codegen_derive_enum_name);
    RUN_TEST(test_codegen_call_result_struct_rewinds_per_pass);
    RUN_TEST(test_codegen_str_repeat_aug_assign);
    RUN_TEST(test_codegen_enum_of_plain);
    RUN_TEST(test_codegen_enum_all_flags);
    RUN_TEST(test_codegen_enum_of_flags);
    RUN_TEST(test_codegen_enum_grouped_members);
    RUN_TEST(test_codegen_enum_int_value);
    RUN_TEST(test_codegen_enum_print_value);
    RUN_TEST(test_codegen_enum_str_hand_written);
    RUN_TEST(test_codegen_enum_str_in_containers);
    RUN_TEST(test_codegen_builtin_pin_local_names);
    RUN_TEST(test_codegen_builtin_pin_task_names);
    RUN_TEST(test_codegen_builtin_pin_macro_fstring);
    RUN_TEST(test_codegen_enum_match_total_no_wildcard);
    RUN_TEST(test_codegen_enum_match_total_or_pattern);
    RUN_TEST(test_codegen_enum_match_cross_enum_or_pattern);
    RUN_TEST(test_codegen_enum_match_cross_enum_all_dead);
    RUN_TEST(test_codegen_enum_match_cross_enum_total);
    RUN_TEST(test_codegen_enum_match_cross_enum_tuple_position);
    RUN_TEST(test_codegen_enum_match_cross_enum_list_element);
    RUN_TEST(test_codegen_enum_match_cross_enum_struct_field);
    RUN_TEST(test_codegen_enum_match_cross_enum_sum_field);
    RUN_TEST(test_codegen_flags_enum);
    RUN_TEST(test_codegen_enum_wide_values);
    RUN_TEST(test_codegen_enum_wide_sizeof);
    RUN_TEST(test_codegen_enum_wide_flags);
    RUN_TEST(test_codegen_int64_min_literal);
    RUN_TEST(test_codegen_int_const_wrap_fold);
    RUN_TEST(test_codegen_int_const_wrap_bitwise);
    RUN_TEST(test_codegen_int_const_wrap_bool);
    RUN_TEST(test_codegen_bool_tilde);
    RUN_TEST(test_codegen_sleep_in_if);
    RUN_TEST(test_codegen_coop_while_native);
    RUN_TEST(test_codegen_coop_loop_in_if);
    RUN_TEST(test_codegen_recv_loop_in_if);
    RUN_TEST(test_codegen_sleep_zero_wake_order);
    RUN_TEST(test_codegen_chan_byref_str);
    RUN_TEST(test_codegen_chan_byref_list_snapshot);
    RUN_TEST(test_codegen_chan_byref_struct);
    RUN_TEST(test_codegen_chan_byref_undelivered);
    RUN_TEST(test_codegen_chan_for_scalar_flow);
    RUN_TEST(test_codegen_coop_chan_for_flow);
    RUN_TEST(test_codegen_chan_for_close_recycled);
    RUN_TEST(test_codegen_chan_for_close_recycle_text);
    RUN_TEST(test_codegen_protocol_satisfaction_checker_rule);
    RUN_TEST(test_codegen_copy_walk_memo_frame_fails);
    RUN_TEST(test_codegen_name_caps);
    RUN_TEST(test_codegen_chan_for_byref_elems);
    RUN_TEST(test_codegen_chan_for_control_flow);
    RUN_TEST(test_codegen_chan_for_main_level);
    RUN_TEST(test_codegen_chan_for_no_close_break);
    RUN_TEST(test_codegen_chan_for_region_slot);
    RUN_TEST(test_codegen_retype_frame_region_slot);
    RUN_TEST(test_codegen_retype_frame_byref_slot_two_members);
    RUN_TEST(test_codegen_retype_gen_stale_member_poison);
    RUN_TEST(test_codegen_tryprop_root_temp_per_union_type);
    RUN_TEST(test_codegen_chan_const_handle);
    RUN_TEST(test_codegen_chan_for_body_fault);
    RUN_TEST(test_codegen_select_struct_capture);
    RUN_TEST(test_codegen_chan_byref_sum);
    RUN_TEST(test_codegen_chan_byref_dict);
    RUN_TEST(test_codegen_chan_byref_list_of_struct);
    RUN_TEST(test_codegen_chan_byref_protocol_and_struct_containers);
    RUN_TEST(test_codegen_chan_byref_nonowner_mints);
    RUN_TEST(test_codegen_chan_byref_none_struct);
    RUN_TEST(test_codegen_sum_none_value);
    RUN_TEST(test_codegen_protocol_none_value);
    RUN_TEST(test_codegen_protocol_none_call_faults);
    RUN_TEST(test_codegen_spawn_past_initial_child_cap);
    RUN_TEST(test_codegen_two_sequential_domains);
    RUN_TEST(test_codegen_borrow_frame_arg_region);
    RUN_TEST(test_codegen_borrow_s4_copy_shape);
    RUN_TEST(test_codegen_region_slot_recv_loop);
    RUN_TEST(test_codegen_region_slot_declines_escape_alias);
    RUN_TEST(test_codegen_region_slot_declines_escapes);
    RUN_TEST(test_codegen_region_slot_declines_extern_reach);
    RUN_TEST(test_codegen_region_slot_numeric_extern);
    RUN_TEST(test_codegen_region_slot_extern_present_unreached);
    RUN_TEST(test_codegen_region_slot_wraps_extern_by_scalar);
    RUN_TEST(test_codegen_region_slot_two_hop_chain);
    RUN_TEST(test_codegen_region_slot_mutual_recursion_declines);
    RUN_TEST(test_codegen_region_slot_print_str_admits);
    RUN_TEST(test_codegen_region_slot_protocol_dispatch_declines);
    RUN_TEST(test_codegen_coop_await_in_domain);
    RUN_TEST(test_codegen_coop_while_await_in_domain);
    RUN_TEST(test_codegen_coop_sleep_in_domain);
    RUN_TEST(test_codegen_nested_coop_await_in_domain);
    RUN_TEST(test_codegen_coop_select_in_domain);
    RUN_TEST(test_codegen_coop_break_in_domain);
    RUN_TEST(test_codegen_coop_byref_await_slot_in_domain);
    RUN_TEST(test_codegen_double_await_same_int);
    RUN_TEST(test_codegen_double_await_same_str);
    RUN_TEST(test_codegen_double_await_same_list);
    RUN_TEST(test_codegen_double_await_same_struct);
    RUN_TEST(test_codegen_double_await_same_set);
    RUN_TEST(test_codegen_double_await_same_dict);
    RUN_TEST(test_codegen_double_await_same_tuple);
    RUN_TEST(test_codegen_double_await_same_sum);
    RUN_TEST(test_codegen_double_await_branches_list);
    RUN_TEST(test_codegen_double_await_outer_loop_struct);
    RUN_TEST(test_codegen_double_await_after_select_str);
    RUN_TEST(test_codegen_double_await_after_select_sum);
    RUN_TEST(test_codegen_double_await_errunion);
    RUN_TEST(test_codegen_double_await_outer_loop_slot);
    RUN_TEST(test_codegen_double_await_two_reads_slot);
    RUN_TEST(test_codegen_gen_spawn_await);
    RUN_TEST(test_codegen_gen_eager_varargs_escapes);
    RUN_TEST(test_codegen_gen_escape_kinds_free);
    RUN_TEST(test_codegen_gen_spawn_early_return);
    RUN_TEST(test_codegen_gen_yield_widens_float);
    RUN_TEST(test_codegen_gen_lazy_interleave);
    RUN_TEST(test_codegen_gen_lazy_break_stops);
    RUN_TEST(test_codegen_gen_lazy_infinite);
    RUN_TEST(test_codegen_gen_lazy_delegate);
    RUN_TEST(test_codegen_gen_lazy_recursive_delegate);
    RUN_TEST(test_codegen_gen_live_set_cut);
    RUN_TEST(test_codegen_gen_lazy_delegate_depth_under_cap);
    RUN_TEST(test_codegen_gen_lazy_delegate_depth_over_cap_faults);
    RUN_TEST(test_codegen_gen_lazy_delegate_depth_boundary_ok);
    RUN_TEST(test_codegen_gen_lazy_delegate_depth_boundary_faults);
    RUN_TEST(test_codegen_gen_eager_delegate_depth_boundary_ok);
    RUN_TEST(test_codegen_gen_eager_delegate_depth_boundary_faults);
    RUN_TEST(test_codegen_gen_eager_collect_depth_boundary_ok);
    RUN_TEST(test_codegen_gen_eager_collect_depth_boundary_faults);
    RUN_TEST(test_codegen_gen_eager_fail_no_leak);
    RUN_TEST(test_codegen_gen_eager_propagate_no_leak);
    RUN_TEST(test_codegen_gen_lazy_struct_kept);
    RUN_TEST(test_codegen_gen_eager_uses_unchanged);
    RUN_TEST(test_codegen_gen_lazy_range_stop_once);
    RUN_TEST(test_codegen_gen_lazy_method_interleave);
    RUN_TEST(test_codegen_gen_lazy_method_delegate_shared_name);
    RUN_TEST(test_codegen_gen_lazy_kwarg_interleave);
    RUN_TEST(test_codegen_gen_lazy_default_interleave);
    RUN_TEST(test_codegen_gen_lazy_kwarg_infinite);
    RUN_TEST(test_codegen_gen_lazy_vararg_stays_eager);
    RUN_TEST(test_codegen_gen_method_protocol_eager);
    RUN_TEST(test_codegen_gen_lazy_match_arms);
    RUN_TEST(test_codegen_gen_lazy_match_str_delegate);
    RUN_TEST(test_codegen_gen_lazy_match_eu);
    RUN_TEST(test_codegen_gen_lazy_for_list);
    RUN_TEST(test_codegen_gen_lazy_for_struct_list);
    RUN_TEST(test_codegen_gen_lazy_for_string_set);
    RUN_TEST(test_codegen_gen_lazy_for_list_mutated);
    RUN_TEST(test_codegen_gen_lazy_loop_ctrl);
    RUN_TEST(test_codegen_gen_lazy_loop_ctrl_defer);
    RUN_TEST(test_codegen_gen_lazy_deleg_loop_ctrl);
    RUN_TEST(test_codegen_gen_lazy_break_in_match_lowers);
    RUN_TEST(test_codegen_named_loop_sync_admits);
    RUN_TEST(test_codegen_named_loop_async_admits);
    RUN_TEST(test_codegen_named_loop_coop_crossing);
    RUN_TEST(test_codegen_parallel_for_min);
    RUN_TEST(test_codegen_parallel_for_inferred_result);
    RUN_TEST(test_codegen_parallel_for_capture_scalar);
    RUN_TEST(test_codegen_parallel_for_capture_array);
    RUN_TEST(test_codegen_parallel_for_capture_both);
    RUN_TEST(test_codegen_parallel_for_capture_multi);
    RUN_TEST(test_codegen_parallel_for_capture_float_bool);
    RUN_TEST(test_codegen_parallel_for_capture_boundary_14);
    RUN_TEST(test_codegen_parallel_for_capture_containers);
    RUN_TEST(test_codegen_parallel_for_capture_pure_func);
    RUN_TEST(test_codegen_parallel_for_checked_shapes_run);
    RUN_TEST(test_codegen_parallel_for_capture_struct);
    RUN_TEST(test_codegen_parallel_for_nd_min);
    RUN_TEST(test_codegen_parallel_for_nd_capture);
    RUN_TEST(test_codegen_parallel_for_user_local_named_array_tensor);
    RUN_TEST(test_codegen_gen_fallible_lazy_interleave);
    RUN_TEST(test_codegen_gen_fallible_ok_path);
    RUN_TEST(test_codegen_gen_fallible_lazy_kwarg_default);
    RUN_TEST(test_codegen_gen_fallible_lazy_method);
    RUN_TEST(test_codegen_gen_fallible_lazy_delegate);
    RUN_TEST(test_codegen_gen_fallible_delegate_defers);
    RUN_TEST(test_codegen_gen_fallible_eager_bind);
    RUN_TEST(test_codegen_gen_fallible_eager_bind_fails);
    RUN_TEST(test_codegen_gen_fallible_break_reuse);
    RUN_TEST(test_codegen_gen_fallible_infinite_break);
    RUN_TEST(test_codegen_gen_fallible_defer_streams);
    RUN_TEST(test_codegen_gen_fallible_nested_pull_in_step);
    RUN_TEST(test_codegen_gen_fallible_spawned_child_pull);
    RUN_TEST(test_codegen_gen_fallible_listeu_task);
    RUN_TEST(test_codegen_gen_fallible_two_elem_types);
    RUN_TEST(test_codegen_eu_typedef_name_collision);
    RUN_TEST(test_codegen_gen_lazy_module_dotted);
    RUN_TEST(test_codegen_gen_fallible_module_dotted);
    RUN_TEST(test_codegen_spawn_fallible_eu_declines);
    RUN_TEST(test_codegen_eu_ok_path);
    RUN_TEST(test_codegen_eu_error_path);
    RUN_TEST(test_codegen_open_missing_error_path);
    RUN_TEST(test_codegen_open_ioerror_cross_module);
    RUN_TEST(test_codegen_eu_match_park_in_arm);
    RUN_TEST(test_codegen_sock_connect_missing_error_path);
    RUN_TEST(test_codegen_sock_path_too_long_faults);
    RUN_TEST(test_codegen_listen_tcp_rendered_path);
    RUN_TEST(test_codegen_float_parse_error_path);
    RUN_TEST(test_codegen_valueerror_cross_module);
    RUN_TEST(test_codegen_fallible_spawn);
    RUN_TEST(test_codegen_select_union_future);
    RUN_TEST(test_codegen_select_name_reuse_lowers);
    RUN_TEST(test_codegen_block_defer_order);
    RUN_TEST(test_codegen_tuple_hetero_native);
    RUN_TEST(test_codegen_tuple_match_native);
    RUN_TEST(test_codegen_or_pattern_positions_native);
    RUN_TEST(test_codegen_or_pattern_structs_native);
    RUN_TEST(test_codegen_or_pattern_binds_native);
    RUN_TEST(test_codegen_match_native_leftovers);
    RUN_TEST(test_codegen_tuple_reassign_native);
    RUN_TEST(test_codegen_eu_reassign_native);
    RUN_TEST(test_codegen_tuple_protocol_ret_native);
    RUN_TEST(test_codegen_tuple_spawn_await_native);
    RUN_TEST(test_codegen_chan_byref_send_from_method);
    RUN_TEST(test_codegen_crossing_alias);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
