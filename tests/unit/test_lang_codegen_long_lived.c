/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_long_lived.c
 * @brief MM v3's long-lived region on both backends (gitea #1185,
 *        docs/memory-management-v3-design.md): stores into outer containers
 *        (S2), values built in the region (S3), carried fields (S4), a
 *        called task's per-call region (W1, W2), List index stores (W3) and
 *        str accumulators (W4a), tests/lang_cases/codegen/73-77; loops
 *        that call back into their own task (gitea #1223), 78; loops
 *        that mint a File or a Socket every pass (§2.6), 81; scopes
 *        that mint nothing, so get no mark (escape_mints.c), 82; and MM
 *        v4's outer stores (gitea #1526, docs/mm-v4-design.md), 117; and
 *        the regions a parking pass's awaited results cross in, given back
 *        with the pass (gitea #1746), 145; and `self` and field paths as
 *        destinations (gitea #1756 S2), 150.
 *
 * Every case reads each kept value back after its loop, and its stdout is
 * an ABSOLUTE expectation; the `scope_rewind_` prefix also runs each under
 * codegen_parity_asan, where a value left in a rewound pass is a
 * use-after-poison. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_long_lived_stores(void)
{
    /* MM v3 S2: long-lived stores in every block context, in a spawned
     * root and in a loop that parks, each kept value read back. */
    assert_codegen_out("scope_rewind_long_lived_keys", "50 7 1965\n");
    assert_codegen_out("scope_rewind_long_lived_contexts",
                       "9 667 5 b1999 4\n3074\n");
    assert_codegen_out("scope_rewind_long_lived_parks", "11 300 4985\n");
    assert_codegen_out("scope_rewind_long_lived_sync_root", "10 6 n0! n5!\n");
    /* MM v3 S3: values built straight in the long-lived region. */
    assert_codegen_out("scope_rewind_long_lived_placed",
                       "7 400 10276 9! 00000000000000000000000000000000 "
                       "293a293b293c293d293e293f293g293h293i293j293k293l293m"
                       "293n293o293p293q\n");
    /* MM v3 S4: carried str fields, every edge, every sink of a read. */
    assert_codegen_out("scope_rewind_carried_fields",
                       "a2990012 a2989! 2991 39635 12 81 a0012 a2499!? "
                       "a2499!\n");
    assert_codegen_out(
        "scope_rewind_carried_field_second_name",
        "A1999 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx B1999\n");
    /* MM v3 W1: a called task's per-call region, adopted at every exit. */
    assert_codegen_out("scope_rewind_ll_call_exits",
                       "10 s0 s450\n3800 7 40 row13 row53\n");
    assert_codegen_out("scope_rewind_ll_call_nested_adopt", "7203\n");
    assert_codegen_out("scope_rewind_ll_call_header_behind", "5 131072 True\n");
    assert_fault_position_after("scope_rewind_ll_call_fault",
                                "return len(out[n + 5])", "10\n");
    /* MM v3 W2: stores into a `mut` parameter, adopted at every exit. */
    assert_codegen_out("scope_rewind_ll_param_exits",
                       "5500 108 row3 row43\n7 v297 4 name499 500\n"
                       "32 d3-0 d0-4 row13\n");
    assert_fault_position_after("scope_rewind_ll_param_fault",
                                "return len(out[n + 5])", "10\n");
    /* MM v3 W3: a str stored into a list index, copied long-lived. */
    assert_codegen_out("scope_rewind_ll_index_stores",
                       "k2700 k2800 k2900 392 q38 q39 q38 m5row6row7!\n");
    assert_fault_position_after("scope_rewind_ll_index_fault", "[3] = s", "");
    /* MM v3 W4a: a str accumulator appends in the long-lived region. */
    assert_codegen_out("scope_rewind_ll_acc_contexts",
                       "40 r0;r50;r100; L0-1|d100-1|d200-1|300-1|d 157 8 "
                       "r0;r50;r100;r150;r200;r250;r300;r350;\n"
                       "<0,a3,a6,a9,> 5630\n");
    assert_codegen_out("scope_rewind_ll_acc_parks",
                       "p0p7p14p21p28p35p42p49p56\n");
    assert_codegen_out("scope_rewind_ll_acc_spawn_shares",
                       "2975 155 start<0><1><\n");
#if defined(VELO_LANG_HAVE_FFI) /* the VM side calls C */
    assert_codegen_out("scope_rewind_ll_acc_c_pointer", "6 abc0c1c2x0x1x2\n");
    assert_codegen_out("scope_rewind_ll_acc_c_pointer_per_call",
                       "206 308 410\n");
    assert_codegen_out("scope_rewind_ll_acc_c_pointer_spawn",
                       "2 1\nabccxyzc\n");
#endif
    assert_fault_position_after("scope_rewind_ll_acc_fault", "print(xs[i])",
                                "1\n2\n3\n");
    /* gitea #1300: an append onto a field, an element or a dict value. */
    assert_codegen_out("scope_rewind_ll_field_append_contexts",
                       "6301 6000 x6x0x1x2x3 1x2x3!012345678\n"
                       "3000 1 3001 3001 3000\n"
                       "1380 <00><11><22><33><44> 988><119999>\n"
                       "2 x0\n2002 x0x1\n4002 x0x1\n2 qz\n1002 qzzz\n"
                       "2002 qzzz\n");
#if defined(VELO_LANG_HAVE_FFI) /* the VM side calls C */
    assert_codegen_out("scope_rewind_ll_field_append_parks",
                       "288 1\n106197\n603 0x1x2x3x4x5x\n");
#endif
    assert_fault_position_after("scope_rewind_ll_field_append_invariant",
                                ".cap = -1", "801 xyyyy\n");
    /* gitea #1373: a pass that deep-copies an outer value rewinds. */
    assert_codegen_out("scope_rewind_deepcopy_pass",
                       "26625 3 2 [\"r0\", \"r0\"]\n");
    /* `.copy()`, and copies whose elements' type has a dunder */
    assert_codegen_out("scope_rewind_copy_pass",
                       "57450 3 r 2 one [\"r0\", \"r0\", \"r0\"]\n");
    assert_fault_position_after("scope_rewind_ll_field_append_fault",
                                "[\"b\"] = d", "0\n01\n012\n0123\n01234\n");
    /* gitea #1407: accumulators appended to in turn, each on its own tail. */
#if defined(VELO_LANG_HAVE_FFI) /* the VM side calls C */
    assert_codegen_out("scope_rewind_interleaved_appends",
                       "2100 2100 0123456789xxx 14000 aaa|012aaa|012 767 667\n"
                       "2000 ddd eeeeeee\n1 a\n2 a!\n501 aa\n502 a!\n"
                       "1001 aa\n1002 a!\n1501 aa\n1502 a!\n");
#endif
    assert_codegen_out("scope_rewind_ll_param_crossings",
                       "21 6 1 row-20-padding-padding-padding "
                       "row-190-padding-padding-padding\n");
    /* gitea #1223: a loop calling back into its own task rewinds; the
     * nested activation runs inside the pass. */
    assert_codegen_out("scope_rewind_self_call_tree",
                       "(n2:(n1:10 n1:11 ) n2:(n1:12 n1:13 n1:14 ) "
                       "n2:(n1:15 n1:16 n1:17 ) ) 40954 25185616\n");
    assert_codegen_out("scope_rewind_self_call_parser", "6380 1802 1802\n");
    assert_codegen_out("scope_rewind_self_call_mutual", "337 43\n");
    assert_fault_position_after("scope_rewind_self_call_fault",
                                "n = n + xs[k + 5]",
                                "0-0\n0-1\n1-0\n1-1\n2-0\n2-1\n3-0\n3-1\n");
    assert_codegen_out("scope_rewind_self_call_outer_store",
                       "1092 4368 k5-0 k0-2\n");
    /* gitea #1223 (b), (c): recursions that widen their classes. */
    assert_codegen_out("scope_rewind_cycle_widen", "9300 166200 46540 x299\n");
    assert_codegen_out("scope_rewind_deep_mutual_build", "690 r99bwbw\n");
    assert_codegen_out(
        "scope_rewind_self_call_returns_param",
        "[0]\n[0]\n[0]\n[21, 1]\n[0]\n[0]\n[0]\n[21, 1]\n[0]\n[0]\n[0]\n[21, "
        "1]\n[22, "
        "2]\n[7]\nstart\nstart\nstart\nt1-2t2-0x\nstart\nstart\nstart\nt1-2t2-"
        "1x\nstart\nstart\nstart\nt1-2t2-2x\nt2-2x\nx\n");
    /* MM v3 §2.4: a pass leaving by return / fail / `!` with a value it
     * made; every other pass rewinds. */
    assert_codegen_out("scope_rewind_exit_edge_values",
                       "[\"r600\", \"s1200\", \"xxxxx\"] <30:34>1020 h300 "
                       "[\"t300\", \"u300\"] 150\nbad444 [\"p444\", \"q444\"] "
                       "50\nstep333 [\"a333\", \"b333\"] 50\n");
    assert_codegen_out("scope_rewind_exit_edge_parks",
                       "[\"piece25\", \"#25\", \"piece25!\"] 40\ngone at 250 "
                       "after 26 k250\n[\"k299\", \"k0\", \"30\"]\ndefer saw "
                       "d40\nd40|\n");
    assert_codegen_out("scope_rewind_exit_edge_scopes",
                       "480 [\"r499\", \"s499\"] label699 row29:29\n[\"18\", "
                       "\"15\"] [\"stopped at 2\"]\n");
    /* MM v3 §2.6: passes that mint a File or a Socket (a pool handle). */
    assert_codegen_out("scope_rewind_pool_handles",
                       "3206 40 pad39\n3531850 300\n");
    /* The language has no file-delete: the case's fixture is removed here. */
    (void)remove("velo_pool_handles.tmp");
    /* gitea #1231: one File per stdio slot and task. */
    assert_codegen_out("scope_rewind_stdio_slots",
                       "0,100,200,300,\n14\nafter close\nsame slot again\n");
    /* MM v4 T0: a pass that only shrinks outer containers rewinds. */
    assert_codegen_out("scope_rewind_shrink_outer",
                       "196 name4 name199 200 row1 row299 0 51 17884\n"
                       "20773 180 1 ccc\nslot179 179\n");
    /* MM v4 T1: outer structs, sums and protocol values stored as is. */
    assert_codegen_out("scope_rewind_keep_outer",
                       "300 600 300 300 row47 50 row49 5 72 35819 29837\n");
    /* MM v4 T2: constructors at the store built in the long-lived region. */
    assert_codegen_out(
        "scope_rewind_build_ctor",
        "200 4242 2 dflt t1997-13979 3998 7 8 80 19309 216500\n");
    /* MM v4 slice C: a helper's stores through a `mut` parameter keep into
     * the region its caller names. */
    assert_codegen_out("scope_rewind_callee_dest",
                       "87 first2999 50 v2957 40 n2999! 3000 40092 50\n");
    /* MM v4 slice C2: a helper's record stores through a `mut` parameter
     * build into the region its caller names. */
    assert_codegen_out("scope_rewind_callee_records",
                       "482 t0-0# 12 280 t1997-13979 7 t1998-13986 3998 25 "
                       "w16 3 20625 369399\n");
}

/* How often @p needle occurs in case @p name's generated C. */
static int
case_count(const char *name, const char *needle)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    int n = count_occurrences(text, needle);
    free(text);
    return n;
}

/* MM v4 T1: every sum or protocol cell a kept-as-is store mints goes to
 * velo__ll (spicked twice, holes, ps, sring, sbyid and pby, plus the setup
 * loop's four constructor appends, T2), and keep_into's append, a
 * destination store (slice C2), to its destination; one in the arena reads
 * freed scratch after the rewind. */
static void
test_keep_outer_cells(void)
{
    TEST_ASSERT_EQUAL_INT(11, case_count("scope_rewind_keep_outer",
                                         "velo_cgproto_cell(velo__ll, "));
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_keep_outer",
                                        "velo_cgproto_cell(velo__dst0, "));
}

/* MM v4 T2: every constructor a long-lived store builds is allocated in
 * velo__ll, nested ones too (7 Toks, 9 Spans, 7 Holes, 2 Nameds with their
 * nullable str and protocol fields), and its str fields copied there; fill's
 * (a per-call task's pass storing into its `mut` parameter, slice C2) in its
 * destination. One built in the arena reads freed scratch after the
 * rewind. */
static void
test_build_ctor_records(void)
{
    TEST_ASSERT_EQUAL_INT(
        7, case_count("scope_rewind_build_ctor", "velo_new_Tok(velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        9, case_count("scope_rewind_build_ctor", "velo_new_Span(velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        7, case_count("scope_rewind_build_ctor", "velo_new_Hole(velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        2, case_count("scope_rewind_build_ctor", "velo_new_Named(velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        0, case_count("scope_rewind_build_ctor", "velo_new_Tok(velo__arena, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count("scope_rewind_build_ctor", "velo_new_Tok(velo__dst0, "));
}

/* MM v4 slice C: each pass names its own region for its root locals (main's
 * and fill2's put_all, chain3 and mixed calls), each helper forwards its
 * destination (chain3 to chain2, chain2 and rec to rec, chain2 to cov_add),
 * and each destination store keeps there (the placed concatenations built
 * there). A call that named none would leave its stores in scratch. The
 * Rec, whose one str field put_all replaces, is carried instead (gitea
 * #2074 part B): its parameter names no region. */
static void
test_callee_destinations(void)
{
    static const char *const k = "scope_rewind_callee_dest";
    TEST_ASSERT_EQUAL_INT(
        2, case_count(k, "velo_lld_put_all(velo__arena, velo__ll, velo__ll, "
                         "velo__ll, NULL, "));
    TEST_ASSERT_EQUAL_INT(2, case_count(k, "velo_lld_chain3(velo__arena, "
                                           "velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        2, case_count(k, "velo_lld_mixed(velo__arena, velo__ll, "));
    TEST_ASSERT_EQUAL_INT(1, case_count(k, "velo_lld_chain2(velo__arena, "
                                           "velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(
        2, case_count(k, "velo_lld_rec(velo__arena, velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(k, "velo_lld_cov_add(velo__arena, velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(6, case_count(k, "velo_cgstr_concat(velo__dst"));
}

/* MM v4 slice C2: each record a helper stores through a destination is
 * built there (6 Toks in parameter 0's, scan's in parameter 1's, the Spans
 * nested in them), and an outer or built sum element's cell is minted there
 * (add_piece's two appends, put_piece's); main and mid name their own
 * region for their root locals, chain and mid forward theirs. One built or
 * minted in the arena or the helper's own region reads freed scratch after
 * the caller's rewind. */
static void
test_callee_records(void)
{
    static const char *const k = "scope_rewind_callee_records";
    TEST_ASSERT_EQUAL_INT(6, case_count(k, "velo_new_Tok(velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(1, case_count(k, "velo_new_Tok(velo__dst1, "));
    TEST_ASSERT_EQUAL_INT(6, case_count(k, "velo_new_Span(velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(1, case_count(k, "velo_new_Mark(velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(3, case_count(k, "velo_cgproto_cell(velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(
        2, case_count(k, "velo_lld_push_tok(velo__arena, velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(
        2, case_count(k, "velo_lld_push_tok(velo__arena, velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(k, "velo_lld_scan(velo__arena, velo__ll, "));
}

/* MM v4 slice C, a call naming no region (gitea #1736): put rewinds no loop
 * and hands no destination on, so its wrapper borrows no region and the
 * body keeps into the call's arena; put_fwd forwards, put_loop rewinds and
 * fill forwards in its loop, so each still borrows one per call (a borrow
 * per op is what bench_shared_coll's Dict floor measures). */
static void
test_callee_no_dest(void)
{
    static const char *const k = "scope_rewind_callee_no_dest";
    assert_codegen_out(k, "5000 5005 97 3 14997 n4950! x1 x4999\n");
    TEST_ASSERT_EQUAL_INT(3, case_count(k, "velo_arena_borrow_spare("));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(k, "velo_llb_put(velo__arena, velo__arena, "));
}

/* gitea #1756 S1: every method with a rewinding loop (and Acc.note, whose
 * receiver keeps a str) has a per-call region: a static `velo_llb_` body its
 * own name wraps, so a direct call, a protocol or sum dispatch, a generic
 * instance and a lambda all reach it through that name. A body that kept
 * into the caller's arena instead reads freed scratch after its rewind. A
 * method in a protocol slot one implementation parks in runs as a task of
 * its own natively and gets none. */
static void
test_method_regions(void)
{
    static const char *const k = "scope_rewind_method_regions";
    assert_codegen_out(k, "200 t199xxxx? t199xxxx! 800 200 b0ju0 b1ju4 300 "
                          "c299/299 240 d0.2 1050 49:7 b39ju\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(k, "velo_llb_Cir___S___parts(velo__arena, &velo__llr, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(k, "velo_llb_Box___G___int___S___show(velo__arena, "
                         "&velo__llr, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(k, "velo_lld_Acc___S___collect(velo__arena, NULL, "));
    TEST_ASSERT_EQUAL_INT(7, case_count(k, "velo_arena_borrow_spare("));
    /* a slot one implementation parks in: no implementation has a region */
    static const char *const a = "scope_rewind_method_async_slot";
    assert_codegen_out(a, "20 s j1-f j4-f\n");
    TEST_ASSERT_EQUAL_INT(0, case_count(a, "velo_llb_"));
    /* the switch takes a method by name and ctypes, a non-satisfier's too */
    static const char *const b = "scope_rewind_method_async_slot_by_ctype";
    assert_codegen_out(b, "25 s t t j4-f\n");
    TEST_ASSERT_EQUAL_INT(0, case_count(b, "velo_llb_"));
}

void
test_mints_nothing(void)
{
    /* Field reads of any type and matches that test, compare and capture
     * mint nothing: check, leftmost's loop, area, classify and named get
     * no mark; only main's loop (it builds a Circle) marks. */
    assert_codegen_out("scope_rewind_mints_nothing_dispatch",
                       "511 8 10906 7\n");
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_mints_nothing_dispatch",
                                        "velo_arena_mark("));
    /* A str built in an arm still rewinds at the helper's return (width),
     * and the recursion over it marks too (walk builds a Big): the peak
     * resident size holds one str, not 2000. */
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_out("mints_in_arm_rss_bounded", "40000000 True\n");
#endif
    TEST_ASSERT_EQUAL_INT(2, case_count("mints_in_arm_rss_bounded",
                                        "velo__cmark = velo_arena_mark("));
    /* Loops whose passes mint nothing, user calls included (total's loop,
     * ack's tail-call loop): only helper marks, once per call. */
    assert_codegen_out("scope_rewind_loop_mints_nothing", "3890 9 125\n");
    TEST_ASSERT_EQUAL_INT(0, case_count("scope_rewind_loop_mints_nothing",
                                        "velo_arena_mark_t velo__amark"));
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_loop_mints_nothing",
                                        "velo__cmark = velo_arena_mark("));
    /* Loops that only store words into containers made before them: no
     * loop mark, no long-lived region (fill's CALL mark stays), the Dict
     * read included: a missing key's fault message is static. */
    assert_codegen_out("scope_rewind_loop_word_stores",
                       "863226 1500 2999 334340000\n");
    TEST_ASSERT_EQUAL_INT(0, case_count("scope_rewind_loop_word_stores",
                                        "velo_arena_mark_t velo__amark"));
    TEST_ASSERT_EQUAL_INT(
        0, case_count("scope_rewind_loop_word_stores", "velo__ll"));
    /* Tasks whose one mint is their returned str: no CALL mark at all. */
    assert_codegen_out("scope_rewind_call_result_mint", "2 22 dd\n");
    TEST_ASSERT_EQUAL_INT(0, case_count("scope_rewind_call_result_mint",
                                        "velo__cmark = velo_arena_mark("));
}

void
test_awaited_regions(void)
{
    /* gitea #1746: a parking pass's awaited str lives in the region it
     * crossed in; the pass rewinds the region pool with the arena, so 30,000
     * passes hold one region, not 30,000 (141 MB before). */
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_out("regions_rewind_rss_bounded", "122910000 True\n");
#endif
    TEST_ASSERT_EQUAL_INT(1, case_count("regions_rewind_rss_bounded",
                                        "velo_lang_region_pool_rewind("));
    /* Kept strs that live in a pass's region are carried out of it, on
     * every edge and from an inner parking loop to an outer one; a later
     * loop reuses the freed regions, so a str left in one reads wrong. */
    assert_codegen_out("scope_rewind_regions_carried",
                       "19500 3250 [299z] [ 299z] [99z]\nb199\n400 v400z\n"
                       "29.19z\n");
    TEST_ASSERT_EQUAL_INT(6, case_count("scope_rewind_regions_carried",
                                        "velo_lang_region_pool_mark("));
    /* a carrying rewind rewinds the regions inside velo_cgstr_carry_rewind */
    TEST_ASSERT_EQUAL_INT(
        7, case_count("scope_rewind_regions_carried",
                      "velo_lang_region_pool_rewind(") +
               case_count("scope_rewind_regions_carried", "_rmark, velo__cy"));
    /* one carrying rewind per edge, each over the pass's regions too */
    TEST_ASSERT_EQUAL_INT(
        6, case_count("scope_rewind_regions_carried", "_rmark, velo__cy"));
}

void
test_recv_loop_regions(void)
{
    /* gitea #1752: a recv loop whose binding keeps no per-binding slot
     * tracks each received region in the pool; the pass rewinds it with the
     * arena, so 30,000 passes hold one region, not 30,000 (145 MB before). */
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_out("recv_regions_rewind_rss_bounded", "122880000 True\n");
#endif
    TEST_ASSERT_EQUAL_INT(1, case_count("recv_regions_rewind_rss_bounded",
                                        "velo_lang_region_pool_rewind("));
    /* Strs kept from a recv pass's region are carried out of it; a later
     * recv loop reuses the freed regions, so a str left in one reads wrong.
     * The loop keeping a received list does not rewind its regions. */
    assert_codegen_out("scope_rewind_recv_regions_carried",
                       "19200 19200 [299] [ 299] [99] [299]\nm199\n297\n");
    TEST_ASSERT_EQUAL_INT(3, case_count("scope_rewind_recv_regions_carried",
                                        "velo_lang_region_pool_mark("));
    /* a carrying rewind rewinds the regions inside velo_cgstr_carry_rewind */
    TEST_ASSERT_EQUAL_INT(3, case_count("scope_rewind_recv_regions_carried",
                                        "velo_lang_region_pool_rewind(") +
                                 case_count("scope_rewind_recv_regions_carried",
                                            "_rmark, velo__cy"));
    TEST_ASSERT_EQUAL_INT(
        2, case_count("scope_rewind_recv_regions_carried", "_rmark, velo__cy"));
}

void
test_frame_borrow_regions(void)
{
    /* gitea #1752: a frame borrower in the program no longer stops every
     * loop's region rewind, only a loop that calls one and a borrower's
     * own loops. */
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_out("fborrow_regions_rewind_rss_bounded",
                       "122910000 True 2\n");
#endif
    TEST_ASSERT_EQUAL_INT(1, case_count("fborrow_regions_rewind_rss_bounded",
                                        "velo_lang_region_pool_rewind("));
    /* The loops that store a minted str through a parking borrower (task,
     * method, from an inner loop) name it their region since gitea #2104
     * and rewind; the loops calling a borrower that writes only a scalar (a
     * task, a protocol dispatch) rewind theirs since gitea #2080, as do the
     * churn loop and the carrying loop; the borrower's own loop (`gather`)
     * rewinds the pool it adopts into since gitea #2156. */
    assert_codegen_out(
        "scope_rewind_fborrow_regions_kept",
        "350 1290 [99z] [299z] [499z] [749z] [999z] 19500 6500 200\n");
    /* a carrying rewind rewinds the regions inside velo_cgstr_carry_rewind */
    TEST_ASSERT_EQUAL_INT(9, case_count("scope_rewind_fborrow_regions_kept",
                                        "velo_lang_region_pool_rewind(") +
                                 case_count("scope_rewind_fborrow_regions_kept",
                                            "_rmark, velo__cy"));
}

static void
test_borrower_loop_regions(void)
{
    /* gitea #2156 / #2153: a loop in a frame borrower (a `mut self` method)
     * awaiting a parking callee's answer rewinds the pool the answer's region
     * joins (its caller's, while borrowed), so 30,000 passes of 4 KB stay
     * flat natively. */
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_out("borrower_loop_regions_rss_bounded",
                       "122910000 True 30000\n");
#endif
    TEST_ASSERT_EQUAL_INT(1, case_count("borrower_loop_regions_rss_bounded",
                                        "velo_lang_region_pool_rewind("));
}

/* gitea #2080: a loop calling a frame borrower rewinds its region pool. A
 * hidden spawn's copied argument (a closure) joins the pool, and
 * the escape walk classes it as minted in the pass: a reply-only borrower
 * (which parks nowhere) and a protocol dispatch reaching a non-parking
 * implementation are hidden spawns too. Each runs under parity-asan. */
void
test_hidden_spawn_regions(void)
{
    assert_codegen_out("scope_rewind_hspawn_reply_closure",
                       "2110\n26020\n6000\n");
    TEST_ASSERT_EQUAL_INT(2, case_count("scope_rewind_hspawn_reply_closure",
                                        "velo_lang_region_pool_rewind("));
    assert_codegen_out("scope_rewind_hspawn_dispatch_closure", "6800\n15000\n");
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_hspawn_dispatch_closure",
                                        "velo_lang_region_pool_rewind("));
    assert_codegen_out("scope_rewind_hspawn_borrowed_struct",
                       "61490 hello-hello- 199\n");
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_hspawn_borrowed_struct",
                                        "_rmark, velo__cy"));
    /* a `mut` closure parameter is copied all the same: the walk binds it
     * as minted in the pass, so the hidden spawn's belt lets it join */
    assert_codegen_out("scope_rewind_hspawn_mut_closure",
                       "6\n39450 4953 505\n");
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_hspawn_mut_closure",
                                        "velo_lang_region_pool_rewind("));
}

/* gitea #2006: a hidden spawn's result is a copy the caller adopts in the
 * pass (a reply-only callee handing back its parameter's field: carried,
 * and kept long-lived in a list from before the loop); and the two shapes
 * #2080 left: a borrower calling a borrower, and a sibling's fault
 * cancelling the borrower mid-park, read by the caller's defer. Each runs
 * under parity-asan. */
static void
test_hidden_spawn_results(void)
{
    assert_codegen_out("scope_rewind_hspawn_reply_returns_param",
                       "1560\nhello-hello- 180 20 3600 hello- 56700\n");
    assert_codegen_out("scope_rewind_hspawn_nested_borrower",
                       "44245 hello- <199> 19900\n");
    TEST_ASSERT_EQUAL_INT(1, case_count("scope_rewind_hspawn_nested_borrower",
                                        "velo_lang_region_pool_rewind("));
    assert_codegen_out("scope_rewind_hspawn_cancel_mid_park",
                       "kept 303 hello- -<5> 5\n");
}

void
test_carried_future(void)
{
    /* gitea #1786: a loop spawning into a future name the code after it
     * awaits rewinds; each rewind keeps the one cell the name holds, with
     * its result's region, so 30,000 passes hold one result, not 30,000. */
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_out("carried_future_rss_bounded", "123018890 29999 True\n");
#endif
    /* the fall-through and the `break` edge */
    TEST_ASSERT_EQUAL_INT(2,
                          case_count("carried_future_rss_bounded",
                                     "velo_lang_future_pool_untrack_since("));
    TEST_ASSERT_EQUAL_INT(2,
                          case_count("carried_future_rss_bounded",
                                     "velo_lang_region_pool_untrack_since("));
    /* Every shape's result read after its loop, a later loop reusing what
     * the rewinds freed; the outer loop around an inner carrying one keeps
     * its passes (its name is bound only inside the inner loop). */
    assert_codegen_out("scope_rewind_carried_future_kept",
                       "r0299 r1299\nr2199\nr3049\nr4050\n9801\nr6004\n"
                       "r6014\nr6024\nr5002\n470415\n");
    TEST_ASSERT_EQUAL_INT(14,
                          case_count("scope_rewind_carried_future_kept",
                                     "velo_lang_future_pool_untrack_since("));
    /* Names bound at several spawn sites, nested loops that each carry,
     * each result read again after a loop reusing the freed memory. */
    assert_codegen_out("scope_rewind_carried_future_rebound",
                       "r0299\nr0139\nr0257\nr0303 r0534\nr0629\n"
                       "r0299 r0139 r0257 r0303 r0534 r0629 61500\n75440\n");
    /* seven (name, loop) carries over six loops, plus g's `break` edge */
    TEST_ASSERT_EQUAL_INT(8,
                          case_count("scope_rewind_carried_future_rebound",
                                     "velo_lang_future_pool_untrack_since("));
    /* A str bound by a declaring `=` is carried by its value's type. */
    assert_codegen_out("scope_rewind_carried_declared_str", "v199 304 60800\n");
    TEST_ASSERT_EQUAL_INT(2, case_count("scope_rewind_carried_declared_str",
                                        "velo_cgstr_carry_rewind("));
    /* A child that faults on every other pass: a failed cell keeps no
     * result; the last one still reads as its fault after the loop. */
    assert_codegen_loaded_pure_out("scope_rewind_carried_future_task_fault",
                                   "fault flaky 20\n115\n");
}

static void
test_carried_early_edge(void)
{
    /* gitea #2095: a rewinding edge (break, continue, break outer) above a
     * carried binding's first write in source order; the VM failed the
     * compile ("a carried binding has no local slot"). */
    assert_codegen_out("scope_rewind_carried_early_edge",
                       "xxx\nxxxxx\nxxxxx\nyyyyy\nyyyyy8\n012\n0123!\n"
                       "012012.\n012012012012012\n3\n105\n105\n"
                       "m3qqqqqqqqqqqqqqqqqqqq\nm5qqqqqqqqqqqqqqqqqqqq\n");
}

static void
test_receiver_destinations(void)
{
    /* gitea #1756 S2: a method call on a struct receiver names the region of
     * the caller's root local, or forwards its own destination, for `self`,
     * through the method's `velo_lld_` entry; a store through a field path
     * keeps into its root's. A call that named none would keep into the
     * method's own region, adopted by the pass's scratch: the rewind frees
     * it under the kept value (use-after-poison under codegen_parity_asan). */
    static const char *const d = "scope_rewind_recv_dest_direct";
    assert_codegen_out(d, "3000 3000 t0ju t2999ju 3000 6001 head2999 k0=0- "
                          "u2 last2999j 4 v2997 3000 junk-2!\n");
    TEST_ASSERT_EQUAL_INT(
        2, case_count(d, "velo_lld_Doc___S___text(velo__arena, velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(d, "velo_lld_Doc___S___tag(velo__arena, velo__ll, "));
    /* three deep from a method's loop, and recursive: each forwards */
    static const char *const f = "scope_rewind_recv_dest_forward";
    assert_codegen_out(f, "3050 <s0x> <s1999x> d0 y1 y2 750\n");
    TEST_ASSERT_EQUAL_INT(
        2, case_count(f, "velo_lld_Buf___S____put(velo__arena, velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(f, "velo_lld_Buf___S____wrap(velo__arena, velo__dst0, "));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(f, "velo_lld_Buf___S___nest(velo__arena, velo__dst0, "));
    /* a protocol dispatch names none; a direct call in a match arm does */
    static const char *const x = "scope_rewind_recv_dest_dispatch";
    assert_codegen_out(x, "50 i:q49 70 p:Iz0z p:Pz69\n");
    TEST_ASSERT_EQUAL_INT(
        2, case_count(x, "velo_lld_Pen___S___note(velo__arena, velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        0, case_count(x, "velo_lld_Ink___S___note(velo__arena, velo__ll, "));
    assert_codegen_out("scope_rewind_recv_dest_generic",
                       "500 998 g49 v499 g0\n");
    assert_codegen_out("scope_rewind_recv_dest_records",
                       "404 n0 root n399 399\n");
    assert_codegen_out("scope_rewind_recv_dest_lambda", "105 l0; lam4; 515\n");
    assert_codegen_out("scope_rewind_recv_dest_parking_caller",
                       "<m0-0<m199-199200\n");
    /* the VM's direct CALL faults on a None receiver as native does */
    assert_codegen("scope_rewind_recv_dest_none_receiver");
}

static void
test_value_scopes(void)
{
    /* gitea #1795: on the VM a long-lived append of a call's str result
     * gives the call back once it has copied the result, and a per-call
     * region that is the string pool itself copies nothing; a wrong free
     * reads reused memory (and fails codegen_parity_asan). */
    assert_codegen_out("scope_rewind_value_scope_call",
                       "900 abc0 t0 H <1>. <3>... t299~ <299>... 300 151 0\n"
                       "bad 9999 29997 klm0 t9998~ <9998>.. 0\n"
                       "900 abc0 t0 H <1>. <3>... t299~ <299>... 300 151 300\n"
                       "bad 9999 29997 klm0 t9998~ <9998>.. 9999\n"
                       "500 pass-00 pass-49499\n");
    assert_codegen_out("scope_rewind_value_scope_callee_keeps", "k3?k49?200\n");
}

static void
test_receiver_carry(void)
{
    /* gitea #1798: a str field a confined method replaces is carried across
     * the caller's rewind: its call names no region for `self` (the plain
     * entry), so the method keeps in the pass, and the rewind copies the
     * field once per replacement. A carry that missed a store reads freed
     * scratch (codegen_parity_asan); a call still naming the caller's
     * region keeps every value until the loop ends (tests/rss). */
    static const char *const f = "scope_rewind_recv_carry_feed";
    assert_codegen_out(f, "3456 31 xx<c397>xxxxx<c398>xxxxxx<c399> 8834 9>\n");
    TEST_ASSERT_EQUAL_INT(
        0, case_count(f, "velo_lld_Rd___S___feed(velo__arena, velo__ll"));
    TEST_ASSERT_EQUAL_INT(1, case_count(f, "velo_cgstr_carry_rewind("));
    /* the token reader's append through `self.open` still names the
     * caller's region; the feed beside it names none */
    static const char *const e = "scope_rewind_recv_carry_events";
    assert_codegen_out(e, "300 1090 t299 [\"t0\", \"t1\", \"t2\"] 5\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(e, "velo_lld_Rd___S___next(velo__arena, velo__ll, "));
    TEST_ASSERT_EQUAL_INT(
        0, case_count(e, "velo_lld_Rd___S___feed(velo__arena, velo__ll"));
    assert_codegen_out("scope_rewind_recv_carry_nested",
                       "497,498,499, 496,497,498,| 12428\n");
    assert_codegen_out("scope_rewind_recv_carry_old_value",
                       "v298! v299! [\"start\", \"v99!\", \"v199!\"]\n");
    /* not confined (it answers `self`): the store keeps as before */
    static const char *const a = "scope_rewind_recv_carry_aliased";
    assert_codegen_out(a, "c299. c299.\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(a, "velo_lld_Cell___S___set(velo__arena, velo__ll, "));
    assert_codegen_out("scope_rewind_recv_carry_list_field",
                       "[299, 300] t299 46240\n");
    assert_codegen_out("scope_rewind_recv_carry_struct_field",
                       "299 4 t299 1690\n");
    assert_codegen_out("scope_rewind_recv_carry_accumulator",
                       "300 012345678901\n");
    assert_codegen_out("scope_rewind_recv_carry_parking_method", "q49? 190\n");
    /* a bytes field carries as a str one does (gitea #2091 Z2), directly
     * and through a field of the root */
    static const char *const b = "scope_rewind_recv_carry_bytes";
    assert_codegen_out(b, "3490 1891 78783c633339393e 1890 5b3339395d\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(b, "velo_cgstr_carry_rewind("));
    /* a parking loop carries it too: the async lowering keeps the loop's
     * carry floor in a task field beside its mark */
    static const char *const p = "scope_rewind_recv_carry_parking_caller";
    assert_codegen_out(p, "198m199-199 1977\n");
    TEST_ASSERT_EQUAL_INT(1,
                          case_count(p, "velo_cgstr_carry_rewind(velo__arena, "
                                        "&velo__t->velo__scope"));
    /* gitea #1854: a receiver a fresh factory made carries as a constructed
     * one does (its feed's call names no region); a factory that keeps the
     * struct it returns leaves the store keeping into the caller's region,
     * and the kept alias reads the last value */
    static const char *const fy = "scope_rewind_recv_carry_factory";
    assert_codegen_out(fy, "3461 31 xx<c397>xxxxx<c398>xxxxxx<c399> 7772\n");
    TEST_ASSERT_EQUAL_INT(
        0, case_count(fy, "velo_lld_Rd___S___feed(velo__arena, velo__ll"));
    TEST_ASSERT_EQUAL_INT(1, case_count(fy, "velo_cgstr_carry_rewind("));
    /* through a module (its import needs the loader: no source grep; the
     * carry is the escape row esc_rcarry_factory_module) */
    assert_codegen_out("scope_rewind_recv_carry_factory_module",
                       "<298><299> 2775\n");
    static const char *const fk = "scope_rewind_recv_carry_factory_kept";
    assert_codegen_out(fk, "c299. c299.\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(fk, "velo_lld_Cell___S___set(velo__arena, velo__ll, "));
    TEST_ASSERT_EQUAL_INT(0, case_count(fk, "velo_cgstr_carry_rewind("));
    /* gitea #2074: a confined method that parks carries too. Its call is
     * a child that allocates in the caller's arena, above the loop's mark,
     * and the rewind copies the field out (codegen_parity_asan; tests/rss/
     * ll_recv_carry_parking.velo pins the bound) */
    static const char *const pr = "scope_rewind_recv_carry_park_recv";
    assert_codegen_out(pr, "yyyy<299> 32586\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(pr, "velo_cgstr_carry_rewind("));
    /* a cancel mid-park: the defer reads the field the cut call left */
    static const char *const pc = "scope_rewind_recv_carry_park_cancel";
    assert_codegen_out(pc, "kept True zz\ndone\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(pc, "velo_cgstr_carry_rewind("));
    /* handing `self` to a spawned task leaves it unconfined */
    static const char *const ps = "scope_rewind_recv_carry_park_spawn_self";
    assert_codegen_out(ps, "98m199 1088\n");
    TEST_ASSERT_EQUAL_INT(0, case_count(ps, "velo_cgstr_carry_rewind("));
    /* a child that keeps (ll_child) keeps into a per-call region it gives
     * back to the caller's arena before the caller resumes: the carry
     * copies out of the given-back chunks, on a cancel too */
    static const char *const pk = "scope_rewind_recv_carry_park_keeps";
    assert_codegen_out(pk, "qqqqqqq<899>100 12264\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(pk, "velo_cgstr_carry_rewind("));
    TEST_ASSERT_EQUAL_INT(1, case_count(pk, "velo_arena_adopt("));
    static const char *const pkc = "scope_rewind_recv_carry_park_keeps_cancel";
    assert_codegen_out(pkc, "kept True zz\ndone\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(pkc, "velo_cgstr_carry_rewind("));
    TEST_ASSERT_EQUAL_INT(1, case_count(pkc, "velo_arena_adopt("));
    /* part B: free tasks the root is passed to carry it as a method's
     * `self` does, a parking one too; the root as two arguments of one call
     * is not carried (the call names its region) */
    static const char *const ft = "scope_rewind_recv_carry_free_task";
    assert_codegen_out(ft, "wwwwwwww/299 17290\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(ft, "velo_cgstr_carry_rewind("));
    static const char *const f2 = "scope_rewind_recv_carry_free_twice";
    assert_codegen_out(f2, "8>.<299>. 2590\n");
    TEST_ASSERT_EQUAL_INT(0, case_count(f2, "velo_cgstr_carry_rewind("));
    /* a callee rebinding its parameter's name (a `for` variable) is not
     * confined; carried, the other struct's field read freed scratch */
    static const char *const fr = "scope_rewind_recv_carry_free_rebound";
    assert_codegen_out(fr, "<298><299> o<0><1><2><3><4><5>< 1391\n");
    TEST_ASSERT_EQUAL_INT(0, case_count(fr, "velo_cgstr_carry_rewind("));
}

/* gitea #2070: a CARRIED PATH FIELD (`o.mid.inner.last`) is copied across
 * each rewind through its path, each step guarded against None, from every
 * block context, and through a parking confined method cut mid-park
 * (docs/outer-mutation-rewind-design.md 7.10). */
static void
test_receiver_carry_paths(void)
{
    static const char *const cx = "scope_rewind_path_carry_contexts";
    assert_codegen_out(cx, "(2999.1)z 1500\n<3000>xxx 1501\n<1999>x 2000\n");
    TEST_ASSERT_EQUAL_INT(3, case_count(cx, "velo_cgstr_carry_rewind("));
    TEST_ASSERT_TRUE(case_count(cx, "->inner)->last") > 0);
    static const char *const pc = "scope_rewind_path_carry_park_cancel";
    assert_codegen_out(pc, "kept 63 <5> 5\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(pc, "velo_cgstr_carry_rewind("));
    /* one call binding two carried paths: the field the callee keeps is
     * the pass's value, copied into the list's region */
    assert_codegen_out("scope_rewind_path_carry_two_paths",
                       "123200 300 v0-v v299-v\n");
    /* a generic intermediate and a generic root: the root's type names
     * the binding */
    static const char *const gn = "scope_rewind_path_carry_generic";
    assert_codegen_out(gn, "v1999- w1999- 2000\n");
    TEST_ASSERT_EQUAL_INT(2, case_count(gn, "velo_cgstr_carry_rewind("));
}

/* gitea #2121: a parking wrapper's method replacing six str fields (five one
 * struct down) carries them all and names no region for `self`; with nine,
 * one more than a scope carries, the loop is not rewound at all (carry-cap),
 * so it never keeps one of them long-lived beside the rewind. */
static void
test_carry_cap(void)
{
    static const char *const w = "scope_rewind_carry_cap_wrapper";
    assert_codegen_out(w, "a2999 b2999 c2999 d2999 e2999 t2999 130 3000 "
                          "5095200 44500\ndone\n");
    TEST_ASSERT_EQUAL_INT(1, case_count(w, "velo_cgstr_carry_rewind("));
    TEST_ASSERT_EQUAL_INT(0, case_count(w, "velo__ch->velo__dst0 = velo__ll;"));
    TEST_ASSERT_TRUE(case_count(w, "->_r)->e)") > 0);
    static const char *const o = "scope_rewind_carry_cap_over";
    assert_codegen_out(o, "a2999 b2999 c2999 d2999 e2999 f2999 g2999 h2999 "
                          "i2999 t2999 130 3000 5095200 44500\ndone\n");
    TEST_ASSERT_EQUAL_INT(0, case_count(o, "velo_cgstr_carry_rewind("));
}

/* gitea #2104: a parking callee keeps through a `mut` parameter into the
 * destination its caller names, handed across the hidden spawn with a
 * keepalive on the task holding it (docs/outer-mutation-rewind-design.md
 * 7.11); each case reads the fields after a later loop reuses what the
 * rewinds freed. */
static void
test_parking_destinations(void)
{
    static const char *const pm = "scope_rewind_park_dest_param";
    assert_codegen_out(pm, "203787800 20000 row 19999  200 e19999s 86700\n");
    TEST_ASSERT_TRUE(case_count(pm, "velo__ch->velo__dst0 = velo__dst0;") > 0);
    TEST_ASSERT_TRUE(case_count(pm, "velo_task_keepalive(&velo__ch->"
                                    "velo__dstka0,") > 0);
    assert_codegen_out("scope_rewind_park_dest_cancel_mid_park",
                       "owner defer row  120 True\ndone\n");
    assert_codegen_out("scope_rewind_park_dest_fault",
                       "errdefer row  120 700\n700700 700 row  120 86700\n");
    assert_codegen_out("scope_rewind_park_dest_nested",
                       "51782800 10000 row 9999  180 86700\n");
    assert_codegen_out("scope_rewind_park_dest_two",
                       "row 4999 180\n"
                       "13380300 50 line 4900 tail 4999 100 86700\n");
    assert_codegen_out("scope_rewind_park_dest_spawned",
                       "2003001 2000 row 1999 r 0 0 86700\n");
    /* a reply-only method: a hidden spawn that parks nowhere (gitea #2107) */
    assert_codegen_out("scope_rewind_park_dest_reply", "336280\n");
    /* the give-up shapes join without a deadline; codegen_parity_asan runs
     * them under one */
    assert_codegen_out("borrow_giveup_park_dest", "done\n");
    assert_codegen_out("borrow_giveup_park_dest_scope", "done\n");
}

static void
test_parking_callees(void)
{
    /* gitea #1756 S3: a called task that parks keeps into a per-call region
     * its child task borrows at its first entry and gives back to the arena
     * it allocates in at its end. Given back too early, or freed instead,
     * a keep through a `mut` parameter reads freed memory
     * (codegen_parity_asan); never borrowed, the loop keeps every pass
     * (tests/rss/ll_parking_callee.velo). */
    static const char *const r = "scope_rewind_park_callee_result";
    assert_codegen_out(r, "45 a0:8 a294:3 "
                          "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 5 10 "
                          "b49:1 17 c98:1\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(r, "velo_arena_borrow_spare(&velo__t->velo__ll, "
                         "&velo__t->velo__arena);"));
    TEST_ASSERT_EQUAL_INT(
        1, case_count(r, "velo_arena_adopt(&velo__t->velo__arena, "
                         "&velo__t->velo__ll);"));
    /* a frame borrower's region is its caller's arena's */
    static const char *const m = "scope_rewind_park_callee_mut_param";
    assert_codegen_out(m, "39 g0gs g39s end 37 b396 37 o396\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(m, "velo_arena_adopt((velo__t->velo__borrow_arena != "
                         "NULL ? velo__t->velo__borrow_arena : "
                         "&velo__t->velo__arena), &velo__t->velo__ll);"));
    assert_codegen_out("scope_rewind_park_callee_outer_refuses",
                       "200 v0 v199\n");
    assert_codegen_out("scope_rewind_park_callee_nested",
                       "242 0.0,0.1,0.2 m0! 59.0,59.1,59.2 m5! 0/00/3t 59! 60 "
                       "<59.2>\n");
    assert_codegen_out("scope_rewind_park_callee_lambda_gen",
                       "240 L0q e0 L237q e79 r0r r79\n");
    assert_codegen_out("scope_rewind_park_callee_method",
                       "30 d87 10 20 s0 s9\n");
    /* an async protocol dispatch runs the parking method as its own task,
     * which borrows and gives back its region as a direct call's does */
    static const char *const x = "scope_rewind_park_callee_dispatch";
    assert_codegen_out(x, "30 10 12 4 14 g0 g9 14 z0 z9\n");
    TEST_ASSERT_EQUAL_INT(
        1, case_count(x, "velo_arena_borrow_spare(&velo__t->velo__ll, "));
    assert_codegen_out("scope_rewind_park_callee_cancel",
                       "kept True s w0#0 w1#1\ndone\n");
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
    RUN_TEST(test_long_lived_stores);
    RUN_TEST(test_mints_nothing);
    RUN_TEST(test_keep_outer_cells);
    RUN_TEST(test_build_ctor_records);
    RUN_TEST(test_callee_destinations);
    RUN_TEST(test_callee_records);
    RUN_TEST(test_awaited_regions);
    RUN_TEST(test_recv_loop_regions);
    RUN_TEST(test_callee_no_dest);
    RUN_TEST(test_method_regions);
    RUN_TEST(test_frame_borrow_regions);
    RUN_TEST(test_borrower_loop_regions);
    RUN_TEST(test_hidden_spawn_regions);
    RUN_TEST(test_hidden_spawn_results);
    RUN_TEST(test_carried_future);
    RUN_TEST(test_carried_early_edge);
    RUN_TEST(test_receiver_destinations);
    RUN_TEST(test_value_scopes);
    RUN_TEST(test_receiver_carry);
    RUN_TEST(test_receiver_carry_paths);
    RUN_TEST(test_carry_cap);
    RUN_TEST(test_parking_destinations);
    RUN_TEST(test_parking_callees);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
