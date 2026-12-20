/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_chan_bind_plan.c
 * @brief The per-binding channel release plan's rule as rows (gitea #1482 and
 *        #1673, velo/lang/chan_bind_plan.h): which names a received
 *        or minted channel may be released from when they are rebound.
 *
 * Each row loads a `tests/lang_cases/chan_bind_plan.velo` case, checks it and
 * asks the plan about the name `r` of its task `t`. A refused shape is one
 * whose value a copy could outlive the rebind; admitting one would free a
 * channel still in use, which only a sanitizer sees at run time, so the
 * rule is pinned here in every build.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/chan_bind_plan.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"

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

/* The plan's answer for `r` in task `t` of case @p name is @p expect. */
static void
row(const char *name, bool expect)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("chan_bind_plan", name, &loaded, &diag),
        name);
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    const velo_ast_node_t *t = NULL;
    for (size_t i = 0; rc == VELO_SUCCESS && i < loaded.merged->items.count;
         i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 1 &&
            d->text[0] == 't') {
            t = d;
        }
    }
    bool got = t != NULL && velo_lang_chan_binding_releases(t, "r", 1);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    char msg[600];
    snprintf(msg, sizeof msg, "%s: %s", name, diag.msg);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(t, name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(expect, got, name);
}

/* Admitted: every read sends on, receives from, closes or loops over the
 * channel, or sends it as a value (the slot retains). */
static void
test_admits_consuming_reads(void)
{
    row("cb_server_loop", true);
    row("cb_for_and_send_value", true);
    row("cb_mint_client_loop", true);
}

/* Refused: a read that copies the value out or hands it on. */
static void
test_refuses_escaping_reads(void)
{
    row("cb_alias", false);
    row("cb_list_element", false);
    row("cb_spawn_argument", false);
    row("cb_call_argument", false);
    row("cb_match_subject", false);
    row("cb_conditional", false);
    row("cb_mint_alias", false);
    row("cb_mint_list_element", false);
    row("cb_mint_spawn_argument", false);
    row("cb_for_rebinds_name", false);
}

/* Refused: a generator's frame runs on whichever task pulls it. */
static void
test_refuses_generator(void)
{
    row("cb_generator", false);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_admits_consuming_reads);
    RUN_TEST(test_refuses_escaping_reads);
    RUN_TEST(test_refuses_generator);
    return UNITY_END();
}
