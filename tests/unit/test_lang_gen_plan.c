/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The shared generator plan (gitea #568 S1, docs/generators-design.md §4.1):
 * its shape table -- one row per case of tests/lang_cases/gen_plan.velo,
 * whose whole `--dump-gen-plan` output is asserted EXACTLY -- and the API's
 * edges. The cross-check of the plan against BOTH backends (every resume
 * point, every live set against the VM bytecode's own liveness, every
 * instance site) runs over the whole corpus, these cases included, in
 * test_lang_exit_plan (gen_plan_xcheck.c). The rows pin what the
 * cross-check cannot see: the PRECISION of the live set (a dead local stays
 * out) and the armed-defer rule (live where the bytecode is not, for the
 * close edge DEC-568-1 adds). */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/gen_plan.h"
#include "velo/lang/loader.h"
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"

#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static char *
slurp(FILE *f)
{
    if (fseek(f, 0, SEEK_END) != 0) {
        return NULL;
    }
    long len = ftell(f);
    if (len < 0 || fseek(f, 0, SEEK_SET) != 0) {
        return NULL;
    }
    char *buf = (char *)malloc((size_t)len + 1);
    if (buf == NULL) {
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)len, f);
    buf[got] = '\0';
    return buf;
}

/* Case @p name's whole `--dump-gen-plan` output must be exactly @p expect. */
static void
row(const char *name, const char *expect)
{
    char *src = velo_case("gen_plan", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char tag[VELO_CASE_NAME_MAX];
    snprintf(tag, sizeof tag, "gen_plan_%s", name);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_case_load_src(src, tag, &loaded, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    size_t n = velo_lang_gen_plan_trace(loaded.merged, out);
    char *got = slurp(out);
    fclose(out);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NOT_EQUAL_MESSAGE((size_t)-1, n, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(got, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, got, name);
    free(got);
}

/* ------------------------------------------------------- the rows --- */

static void
test_gen_plan_liveness(void)
{
    /* `t` is written before every later read and `n` read only before the
     * loop: both dead at the yield; `acc` read after it; the range's
     * variable is rebound each pass, so only its cursor survives. */
    row("gp_liveness", "gen-plan: g@6: 1 resume point, 0 sites\n"
                       "resume: g@12:9 #1: acc, cursor@9\n"
                       "gen-plan: main@15: 0 resume points, 1 site\n"
                       "site: main@17:5 g: vm heap, native stack\n");
}

static void
test_gen_plan_armed_defer(void)
{
    /* #1: `tag` is live ONLY because the defer armed there reads it (every
     * ordinary exit rewrites it first; the bytecode has it dead): the
     * abandonment close of DEC-568-1 -- each point's CLOSE row (gitea #568
     * S4) runs it. #2: the exhaustion edge reads it. */
    row("gp_armed_defer", "gen-plan: g@5: 2 resume points, 0 sites\n"
                          "resume: g@10:5 #1: tag\n"
                          "close: g@10:5 #1: defer@8\n"
                          "resume: g@12:5 #2: tag\n"
                          "close: g@12:5 #2: defer@8\n"
                          "gen-plan: main@14: 0 resume points, 1 site\n"
                          "site: main@16:5 g: vm heap, native stack\n");
}

static void
test_gen_plan_delegation(void)
{
    /* The delegated yield keeps the inner instance's handle (an arena cell
     * natively), the plain one the range cursor; points numbered in walk
     * order across the two loops. */
    row("gp_delegation", "gen-plan: inner@5: 1 resume point, 0 sites\n"
                         "resume: inner@8:9 #1: cursor@7\n"
                         "gen-plan: outer@10: 2 resume points, 1 site\n"
                         "resume: outer@12:5 #1: handle@12\n"
                         "close: outer@12:5 #1: inner@12\n"
                         "resume: outer@14:9 #2: cursor@13\n"
                         "site: outer@12:5 inner: vm heap, native arena\n"
                         "gen-plan: main@16: 0 resume points, 1 site\n"
                         "site: main@18:5 outer: vm heap, native stack\n");
}

static void
test_gen_plan_method_while_match(void)
{
    /* The NAME row qualifies a method; a `while` has no cursor; a match
     * arm's capture `r` is written by the arm, so dead at its yield. */
    row("gp_method_while_match",
        "gen-plan: Ctr.ticks@9: 2 resume points, 0 sites\n"
        "resume: Ctr.ticks@15:21 #1: self, i\n"
        "resume: Ctr.ticks@17:21 #2: self, i\n"
        "gen-plan: main@20: 0 resume points, 1 site\n"
        "site: main@23:5 Ctr.ticks: vm heap, native stack\n");
}

static void
test_gen_plan_gen_slot(void)
{
    /* A `!` inside the delegation loop frees its instance: the VM's hidden
     * handle copy is live beside the handle. */
    row("gp_gen_slot", "gen-plan: nums@15: 1 resume point, 0 sites\n"
                       "resume: nums@18:9 #1: cursor@17\n"
                       "gen-plan: g@20: 1 resume point, 1 site\n"
                       "resume: g@24:9 #1: handle@22, gen-slot@22\n"
                       "close: g@24:9 #1: inner@22\n"
                       "site: g@22:5 nums: vm heap, native arena\n"
                       "gen-plan: run@26: 0 resume points, 1 site\n"
                       "site: run@28:5 g: vm heap, native stack\n");
}

static void
test_gen_plan_generic_eager(void)
{
    /* A clone's NAME carries its type arguments (the template itself is
     * skipped); an only-eagerly-collected generator still has its plan. */
    row("gp_generic_eager", "gen-plan: squares@9: 1 resume point, 0 sites\n"
                            "resume: squares@12:9 #1: cursor@11\n"
                            "gen-plan: main@14: 0 resume points, 1 site\n"
                            "site: main@16:5 rep[str]: vm heap, native stack\n"
                            "gen-plan: rep[str]@4: 1 resume point, 0 sites\n"
                            "resume: rep[str]@7:9 #1: x, cursor@6\n");
}

static void
test_gen_plan_parking_consumer(void)
{
    /* F9: the consuming loop parks, so native keeps the instance in the
     * task's frame (gitea #636); the sleep is the task's one resume state. */
    row("gp_parking_consumer",
        "gen-plan: g@5: 1 resume point, 0 sites\n"
        "resume: g@8:9 #1: cursor@7\n"
        "gen-plan: main@10: 0 resume points, 1 site\n"
        "site: main@12:5 g: vm heap, native async-frame\n"
        "state: main@13:9 #1 park\n");
}

static void
test_gen_plan_resume_states(void)
{
    /* gitea #636: the RESUME STATES row in the coroutine walker's order --
     * the coop loop's state (keyed on its body) at its entry, BEFORE the
     * sleep inside it (the cancel plan lists its yield after); then the
     * await; then the Domain's drain-join (keyed on the WITH, scope 0). A
     * plant that numbers the coop state at its park position fails here
     * and fails every coop-loop emission (cg_resume_state). */
    row("gp_resume_states", "gen-plan: g@10: 1 resume point, 0 sites\n"
                            "resume: g@13:9 #1: cursor@12\n"
                            "gen-plan: main@15: 0 resume points, 1 site\n"
                            "site: main@18:5 g: vm heap, native stack\n"
                            "state: main@20:28 #1 coop\n"
                            "state: main@21:9 #2 park\n"
                            "state: main@24:14 #3 park\n"
                            "state: main@22:5 #4 park join=0\n");
}

static void
test_gen_plan_indexed(void)
{
    /* Native's step re-reads `xs` at every head (the VM holds it on its
     * operand stack): live across the yield; a range's step `k` and stop `n`
     * are read once, so neither is. */
    row("gp_indexed", "gen-plan: each@6: 1 resume point, 0 sites\n"
                      "resume: each@9:9 #1: xs, cursor@8\n"
                      "gen-plan: stepped@11: 1 resume point, 0 sites\n"
                      "resume: stepped@14:9 #1: cursor@13\n"
                      "gen-plan: main@16: 0 resume points, 1 site\n"
                      "site: main@19:5 each: vm heap, native stack\n");
}

static void
test_gen_plan_api_edges(void)
{
    velo_lang_gen_plan_t *plan = (velo_lang_gen_plan_t *)1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_gen_plan_create(NULL, NULL, &plan));
    TEST_ASSERT_NULL(plan);
    velo_lang_gen_plan_destroy(NULL);
    TEST_ASSERT_NULL(velo_lang_gen_plan_point(NULL, NULL));
    TEST_ASSERT_NULL(velo_lang_gen_plan_site(NULL, NULL));
    TEST_ASSERT_EQUAL_STRING(
        "heap", velo_lang_gen_storage_id(VELO_LANG_GEN_STORAGE_HEAP));
    TEST_ASSERT_EQUAL_STRING(
        "async-frame",
        velo_lang_gen_storage_id(VELO_LANG_GEN_STORAGE_ASYNC_FRAME));
    TEST_ASSERT_EQUAL_STRING(
        "?", velo_lang_gen_storage_id(VELO_LANG_GEN_STORAGE_COUNT));
    TEST_ASSERT_EQUAL_STRING(
        "gen-slot", velo_lang_gen_live_kind_id(VELO_LANG_GEN_LIVE_GEN_SLOT));
    TEST_ASSERT_EQUAL_STRING(
        "?", velo_lang_gen_live_kind_id(VELO_LANG_GEN_LIVE_KIND_COUNT));
    /* The NAME row is cut at the buffer, always terminated. */
    static const char clone[] = "rep" VELO_MANGLE_SEP "G" VELO_MANGLE_SEP "int";
    velo_ast_node_t decl = {.kind = VELO_AST_TASK_DECL,
                            .text = clone,
                            .text_len = (uint32_t)(sizeof clone - 1)};
    char name[16];
    velo_lang_gen_plan_decl_name(NULL, &decl, name, sizeof name);
    TEST_ASSERT_EQUAL_STRING("rep[int]", name);
    char tiny[4];
    velo_lang_gen_plan_decl_name(NULL, &decl, tiny, sizeof tiny);
    TEST_ASSERT_EQUAL_STRING("rep", tiny);
    /* A clone at a NESTED argument names itself by its source spelling: its
     * mangled name's inner joints are not extra arguments. */
    static const char nested[] =
        "m" VELO_MANGLE_SEP "M" VELO_MANGLE_SEP "rep" VELO_MANGLE_SEP
        "G" VELO_MANGLE_SEP "Box" VELO_MANGLE_SEP "G" VELO_MANGLE_SEP "int";
    static const char nested_src[] = "rep[Box[int]]";
    velo_ast_node_t ndecl = {.kind = VELO_AST_TASK_DECL,
                             .text = nested,
                             .text_len = (uint32_t)(sizeof nested - 1),
                             .src_name = nested_src,
                             .src_name_len = (uint32_t)(sizeof nested_src - 1),
                             .mono_clone = true};
    char nname[32];
    velo_lang_gen_plan_decl_name(NULL, &ndecl, nname, sizeof nname);
    TEST_ASSERT_EQUAL_STRING("m.rep[Box[int]]", nname);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_gen_plan_trace(NULL, stdout));
    /* No sink installed: a note is a no-op. */
    TEST_ASSERT_FALSE(velo_lang_gen_rec_active());
    velo_lang_gen_rec_note(NULL);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_gen_plan_liveness);
    RUN_TEST(test_gen_plan_armed_defer);
    RUN_TEST(test_gen_plan_delegation);
    RUN_TEST(test_gen_plan_method_while_match);
    RUN_TEST(test_gen_plan_gen_slot);
    RUN_TEST(test_gen_plan_generic_eager);
    RUN_TEST(test_gen_plan_parking_consumer);
    RUN_TEST(test_gen_plan_resume_states);
    RUN_TEST(test_gen_plan_indexed);
    RUN_TEST(test_gen_plan_api_edges);
    return UNITY_END();
}
