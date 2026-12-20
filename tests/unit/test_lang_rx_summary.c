/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_rx_summary.c
 * @brief The checker's RECEIVE SUMMARY (gitea #505, typecheck_rx.c): the
 *        TASK_DECL `rx_params` and `Chan()` mint `rx_hold` stamps the
 *        quiescence rule's exact pass reads at run time.
 *
 * Cases live in tests/lang_cases/rx_summary.velo. The runtime half (a
 * stamped spawn counts its child, a stamped mint holds its channel) is
 * pinned by the codegen-parity cases native_ask_quiescence_* on both
 * backends; this file pins what the checker decides, including the
 * untrackable receives that must hold every channel.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"

#include "test_velo_load.h"
#include "unity.h"

static velo_lang_loaded_t g_loaded;
static velo_lang_typeinfo_t *g_types;

void
setUp(void)
{
    memset(&g_loaded, 0, sizeof g_loaded);
    g_types = NULL;
}

void
tearDown(void)
{
    velo_lang_typeinfo_free(g_types);
    velo_lang_loaded_free(&g_loaded);
}

/* Load + record-check case @p name into the globals. */
static void
check_case(const char *name)
{
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("rx_summary", name, &g_loaded, &diag),
        name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_typecheck_types(g_loaded.merged, &diag, &g_types), diag.msg);
}

static const velo_ast_node_t *
task_named(const char *name)
{
    const velo_ast_node_t *prog = g_loaded.merged;
    size_t len = strlen(name);
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == len &&
            memcmp(d->text, name, len) == 0) {
            return d;
        }
    }
    TEST_FAIL_MESSAGE(name);
    return NULL;
}

typedef struct {
    const char *name;
    const velo_ast_node_t *mint;
} mint_q_t;

static velo_ast_visit_t
mint_visit(const velo_ast_node_t *n, void *ctx)
{
    mint_q_t *q = ctx;
    size_t len = strlen(q->name);
    if (n->kind == VELO_AST_LET && n->text_len == len &&
        memcmp(n->text, q->name, len) == 0 && n->b != NULL &&
        n->b->kind == VELO_AST_CALL) {
        q->mint = n->b;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The `Chan()` mint main binds to @p local. */
static bool
main_mint_held(const char *local)
{
    mint_q_t q = {local, NULL};
    (void)velo_ast_visit(task_named("main")->b, mint_visit, &q);
    TEST_ASSERT_NOT_NULL_MESSAGE(q.mint, local);
    return q.mint->rx_hold;
}

/* A receiving parameter sets its bit; passing a parameter on to a spawned
 * receiver sets the passer's bit too (the summary is transitive through
 * spawns); a mint whose task only SPAWNS its receiver is not held by it
 * (the child counts itself). */
static void
test_param_bits_through_spawns(void)
{
    check_case("rx_param_and_spawn");
    TEST_ASSERT_EQUAL_HEX32(0x1u, task_named("server")->rx_params);
    TEST_ASSERT_EQUAL_HEX32(0x2u, task_named("sup")->rx_params);
    TEST_ASSERT_EQUAL_HEX32(0x0u, task_named("main")->rx_params);
    TEST_ASSERT_FALSE(main_mint_held("i"));
    TEST_ASSERT_FALSE(main_mint_held("j"));
}

/* The minting task holds a channel it receives on itself — directly or
 * through a synchronous call — but not one only a spawned child takes. */
static void
test_mint_held_direct_and_call(void)
{
    check_case("rx_mint_direct_and_call");
    TEST_ASSERT_EQUAL_HEX32(0x1u, task_named("take")->rx_params);
    TEST_ASSERT_TRUE(main_mint_held("a"));
    TEST_ASSERT_TRUE(main_mint_held("b"));
    TEST_ASSERT_FALSE(main_mint_held("n"));
}

/* A receive the summary cannot follow holds EVERY mint of the program and
 * clears the bits: the exact pass then fails nothing (the coarse rule). */
static void
test_untrackable_alias_holds_all(void)
{
    check_case("rx_untrackable_alias");
    TEST_ASSERT_EQUAL_HEX32(0x0u, task_named("server")->rx_params);
    TEST_ASSERT_TRUE(main_mint_held("i"));
    TEST_ASSERT_TRUE(main_mint_held("j"));
}

static void
test_untrackable_field_holds_all(void)
{
    check_case("rx_untrackable_field");
    TEST_ASSERT_TRUE(main_mint_held("i"));
    TEST_ASSERT_TRUE(main_mint_held("j"));
}

/* A body-less task may take calls off a request channel unseen. */
static void
test_untrackable_extern_holds_all(void)
{
    check_case("rx_untrackable_extern");
    TEST_ASSERT_TRUE(main_mint_held("a"));
    TEST_ASSERT_TRUE(main_mint_held("b"));
}

/* No request channel is received anywhere: nothing is held. */
static void
test_no_receive_holds_nothing(void)
{
    check_case("rx_no_receive");
    TEST_ASSERT_EQUAL_HEX32(0x0u, task_named("asker")->rx_params);
    TEST_ASSERT_FALSE(main_mint_held("i"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_param_bits_through_spawns);
    RUN_TEST(test_mint_held_direct_and_call);
    RUN_TEST(test_untrackable_alias_holds_all);
    RUN_TEST(test_untrackable_field_holds_all);
    RUN_TEST(test_untrackable_extern_holds_all);
    RUN_TEST(test_no_receive_holds_nothing);
    return UNITY_END();
}
