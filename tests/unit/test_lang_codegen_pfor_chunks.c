/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_pfor_chunks.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * A CHUNKED `parallel for` (gitea #1733, docs/parallel-for.md §13): its
 * iterations run in at most 256 children, so a range longer than the task
 * registry runs; a channel capture keeps one child per iteration; a body that
 * parks still lowers natively (gitea #1745). The
 * desugar's shape is pinned on the checked tree (the bound itself), every
 * run ABSOLUTELY on both backends.
 *
 * Also the sequential Array comprehension (gitea #2041 AP1), the shape the
 * automatic parallel rewrite will target.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/144_pfor_chunks.velo and
 * 169_array_comprehensions.velo, the shared harness in
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h"
#include "unity.h"

/* Does @p n's text start with @p prefix? */
static bool
text_starts(const velo_ast_node_t *n, const char *prefix)
{
    size_t len = strlen(prefix);
    return n != NULL && n->text != NULL && n->text_len >= len &&
           memcmp(n->text, prefix, len) == 0;
}

/* What the desugar of main's `parallel for` spawns over. */
typedef struct {
    const velo_ast_node_t *spawn_loop; /* the FOR holding the pfor spawn */
    bool grain;       /* main binds a `grain___I___<n>` chunk length */
    bool grain_bound; /* ... whose init holds the bound, `256` */
    bool coop_driver; /* the chunk driver's loop is a `coop for` */
} pfor_walk_t;

static velo_ast_visit_t
bound_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->kind == VELO_AST_INT && n->text_len == 3 &&
        memcmp(n->text, "256", 3) == 0) {
        *(bool *)ctx = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
spawn_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_SPAWN && n->pfor_spawn ? VELO_AST_VISIT_STOP
                                                      : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
shape_visit(const velo_ast_node_t *n, void *ctx)
{
    pfor_walk_t *w = ctx;
    if (n->kind == VELO_AST_LET && text_starts(n, "grain___I___")) {
        w->grain = true;
        (void)velo_ast_visit(n->b, bound_visit, &w->grain_bound);
    }
    if (n->kind == VELO_AST_FOR && n->c != NULL &&
        velo_ast_visit(n->c, spawn_visit, NULL)) {
        w->spawn_loop = n;
    }
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
coop_for_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_FOR && n->flag ? VELO_AST_VISIT_STOP
                                              : VELO_AST_VISIT_DESCEND;
}

/* Check case @p name and walk main's desugared `parallel for`: @p range_args
 * is the arity of the `range` its spawn loop iterates, @p bounded whether a
 * chunk length `(<count> + 255) // 256` is bound, @p coop whether a spawned
 * `__pfor` task loops in a `coop for` (the chunk driver yields on time). */
static void
pfor_shape(const char *name, size_t *range_args, bool *bounded, bool *coop)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    pfor_walk_t w = {NULL, false, false, false};
    const velo_ast_node_t *prog = loaded.merged;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 4 &&
            memcmp(d->text, "main", 4) == 0) {
            (void)velo_ast_visit(d->b, shape_visit, &w);
        }
        if (d->kind == VELO_AST_TASK_DECL && text_starts(d, "__pfor___I___") &&
            velo_ast_visit(d->b, coop_for_visit, NULL)) {
            w.coop_driver = true;
        }
    }
    *range_args = w.spawn_loop != NULL && w.spawn_loop->b != NULL
                      ? w.spawn_loop->b->items.count
                      : 0;
    *bounded = w.grain && w.grain_bound;
    *coop = w.coop_driver;
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* The bound: a chunkable loop spawns over `range(0, <count>, <grain>)`,
 * `<grain> = (<count> + 255) // 256`, so at most 256 children run; a loop
 * capturing a Chan keeps `range(n)`, one child per iteration. */
static void
test_pfor_chunk_bound(void)
{
    size_t args = 0;
    bool bounded = false;
    bool coop = false;
    pfor_shape("pfor_chunked_large_range", &args, &bounded, &coop);
    TEST_ASSERT_EQUAL_size_t(3, args);
    TEST_ASSERT_TRUE_MESSAGE(bounded,
                             "the chunk length is (count + 255) // 256");
    TEST_ASSERT_TRUE_MESSAGE(coop, "the chunk driver's loop is a coop for");
    pfor_shape("pfor_chunked_parking_body", &args, &bounded, &coop);
    TEST_ASSERT_EQUAL_size_t(3, args);
    TEST_ASSERT_TRUE(bounded);
    pfor_shape("pfor_chan_capture_one_child_each", &args, &bounded, &coop);
    TEST_ASSERT_EQUAL_size_t(1, args);
    TEST_ASSERT_FALSE(bounded);
    TEST_ASSERT_FALSE(coop);
}

#if VELO_CG_RUNS

/* A `parallel for` child reads a captured List of int by pointer, never a
 * region copy per chunk (gitea #2044; velo_lang_cross_pfor_shares). */
static void
test_pfor_list_capture_shared(void)
{
    char *c = scope_case_text("pfor_containers");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(c, "velo__ch->xs=xs;"),
                                 "the List crosses by pointer");
    TEST_ASSERT_NULL_MESSAGE(strstr(c, "velo_cglist_i64_dup"),
                             "no per-chunk copy of the List");
    free(c);
}

static void
test_pfor_chunked_runs(void)
{
    assert_codegen_out("pfor_chunked_large_range", "1200000\n3\n21\n");
    assert_codegen_out("pfor_chunked_shapes", "0\n0\n300\ncount\ncount\n");
    assert_codegen_out("pfor_chan_capture_one_child_each", "22500\n");
    /* runs native, not the VM fallback: a parking body inside a chunk */
    assert_codegen_out("pfor_chunked_parking_body", "45750\n302\n");
    assert_codegen_out("pfor_error_in_slot", "5 ok 20\n10 bad 7\n1000 bad 7\n");
    assert_fault_position_msg(
        "fault_pfor_chunked_body_propagates", "for i in range(100000)",
        "a spawned task failed: __pfor (spawned at line 5): division by zero");
    /* one child per iteration past the registry: refused up front, the
     * same on both backends (docs/parallel-for.md §14.2) */
    assert_fault_position_msg_after(
        "fault_pfor_per_iteration_past_registry", "for i in range(n)", "3\n",
        "parallel for: a Chan, shared or TLS capture needs a task per "
        "iteration, at most 65534; split the range");
    /* a plain call of a callee native runs as a child future cuts a long
     * fault message at a child's bound on both backends; one that cannot
     * suspend keeps it whole */
    assert_fault_position_msg_after(
        "fault_plain_call_parking_long", "fault(", "1\n",
        "w00 w01 w02 w03 w04 w05 w06 w07 w08 w09 w10 w11 w12 w13 w14 w15 w16 "
        "w17 w18 w19 w20 w21 w22 w23 w24 …");
    assert_fault_position_msg_after(
        "fault_plain_call_plain_long", "fault(", "1\n",
        "w00 w01 w02 w03 w04 w05 w06 w07 w08 w09 w10 w11 w12 w13 w14 w15 w16 "
        "w17 w18 w19 w20 w21 w22 w23 w24 w25 w26 w27 w28 w29 w30 w31 w32 w33 "
        "w34 w35 w36 w37 w38 w39");
    assert_fault_position_msg_after(
        "fault_plain_call_parking_fixed_long",
        "x = p.a_really_long_method_name_"
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
        "xxxxxxxxxxxxxxxxxxxx()",
        "1\n",
        "cannot call method "
        "'a_really_long_method_name_"
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx…");
}

/* A list comprehension as the value of an `Array[F]` binding fills a
 * pre-sized buffer in index order on both backends (gitea #2041 AP1,
 * tests/lang_cases/codegen/169_array_comprehensions.velo): every iterable
 * shape, range's arguments evaluated once, the binding in nested blocks and
 * a method, a generator collected first, and faults positioned at the
 * binding (an element's, and an element that resizes its source). */
static void
test_array_comprehensions(void)
{
    assert_codegen_out("array_comp_fill", "7 16 5\n"
                                          "3 4\n"
                                          "3 10 2\n"
                                          "6\n"
                                          "9.5 8\n"
                                          "0\n"
                                          "5\n"
                                          "3\n");
    assert_codegen_out("array_comp_count_once", "arg 1\n"
                                                "arg 4\n"
                                                "3 10\n"
                                                "arg 0\n"
                                                "arg 9\n"
                                                "arg 4\n"
                                                "3 8\n");
    assert_codegen_out("array_comp_block_contexts", "13 12\n");
    assert_fault_position("array_comp_element_faults", "a: Array[I64]");
    assert_codegen_out("array_comp_collected_generator", "4 2 8\n");
    assert_fault_position_msg(
        "array_comp_resized_faults", "s: Array[I64]",
        "an Array comprehension's iterable changed size while it ran");
    assert_codegen_out("array_comp_fixed_targets", "loud 5\n"
                                                   "loud 6\n"
                                                   "9 4 5.5 106 7 11 -1 1 4 "
                                                   "16\n");
    assert_fault_position_msg(
        "array_comp_fixed_length_faults", "a: Array[F64, 3]",
        "an Array comprehension's element count is not its target's length");
    assert_fault_position_msg(
        "array_comp_fixed_length_faults_sequential", "b: Array[I64, 3]",
        "an Array comprehension's element count is not its target's length");
}

/* An Array binding's comprehension over a range, rewritten into the chunk
 * task velo_par_fill runs (gitea #2041 AP3,
 * tests/lang_cases/codegen/172_par_comprehensions.velo): the same values in
 * every block context and range shape, the arguments evaluated once, and the
 * lowest index's fault at the element's position. */
static void
test_par_comprehensions(void)
{
    assert_codegen_out("par_comp_block_contexts", "2527 2125 634 62 62 843\n"
                                                  "deferred 45\n");
    assert_codegen_out("par_comp_ranges", "arg 2\n"
                                          "arg 7\n"
                                          "5 20 60\n"
                                          "arg 20\n"
                                          "arg 1\n"
                                          "arg -6\n"
                                          "4 20 2\n"
                                          "0\n"
                                          "2 28\n"
                                          "3.5 3.5\n");
    assert_fault_position_msg("par_comp_lowest_fault", "fault(f\"bad {i}\")",
                              "bad 30");
}

/* AP4 (tests/lang_cases/codegen/174_par_containers.velo): container
 * iterables, a List filled in place, the shapes left sequential, a List
 * fill's lowest fault, and `parallel for` over a container (gitea #2043)
 * reading a captured List (gitea #2044). */
static void
test_par_containers(void)
{
    assert_codegen_out("par_comp_containers", "1 26 6\n"
                                              "4 676\n"
                                              "10 6\n"
                                              "2.5 52.5\n"
                                              "[3, 9, 15, 21]\n"
                                              "[True, True, True, True]\n"
                                              "[9, 15, 21]\n"
                                              "0\n");
    assert_codegen_out("par_comp_kept", "[\"0\", \"1\", \"2\"]\n"
                                        "[3, 5, 7, 9]\n"
                                        "6\n"
                                        "[0, 3, 6, 9]\n");
    assert_fault_position_msg("par_list_lowest_fault", "fault(f\"bad {i}\")",
                              "bad 30");
    assert_codegen_out("par_list_block_contexts",
                       "deferred 42\n"
                       "[30, 6, 10, 0, 2, 6, 18, 303, 4]\n");
    assert_codegen_out("pfor_containers", "1 28 10\n"
                                          "4 10\n"
                                          "8 4\n"
                                          "27 27\n");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    /* The VM oracle runs in this process: the SIGPIPE disposition must match
     * the compiled side's driver (velo_test_ignore_sigpipe says why). */
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
    RUN_TEST(test_pfor_chunk_bound);
#if VELO_CG_RUNS
    RUN_TEST(test_pfor_list_capture_shared);
    RUN_TEST(test_pfor_chunked_runs);
    RUN_TEST(test_array_comprehensions);
    RUN_TEST(test_par_comprehensions);
    RUN_TEST(test_par_containers);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
