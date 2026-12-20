/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_bytecode_ops.c
 * @brief The opcode tables generated from vm_ops.spec (gitea #410 S1).
 *
 * The enum and the info table are two expansions of one spec, so they cannot
 * drift apart structurally; what this pins is the CONTENT: every opcode is
 * named and unique, the names are in enum order, the numbering anchors hold,
 * and a few known stack effects are right (a wrong number in the spec is the
 * one error the generator cannot catch). Also CALL_NATIVE's packed operand
 * (VELO_NATIVE_ARG) at its field limits, and a compiled program whose native
 * calls fill each field (gitea #1475; cases in
 * tests/lang_cases/native_rows.velo).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/bytecode.h"
#include "velo/lang/lexer.h"
#include "velo/lang/native.h" /* velo_lang_native_find (the rows' indices) */
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h" /* VELO_LANG_MAX_ARGS */
#include "velo/lang/vm.h"

#include "test_velo_case.h" /* velo_case: load a case from tests/lang_cases */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void
test_every_opcode_has_a_nonempty_name_and_doc(void)
{
    for (unsigned op = 0; op < VELO_OP_COUNT; op++) {
        const velo_op_info_t *info = velo_op_info(op);
        TEST_ASSERT_NOT_NULL(info);
        TEST_ASSERT_TRUE(info->name != NULL && info->name[0] != '\0');
        TEST_ASSERT_TRUE(info->doc != NULL && info->doc[0] != '\0');
        TEST_ASSERT_EQUAL_STRING(info->name, velo_op_name(op));
        TEST_ASSERT_TRUE(info->arg_kind <= VELO_OPARG_PACKED);
    }
}

static void
test_opcode_names_are_unique(void)
{
    for (unsigned a = 0; a < VELO_OP_COUNT; a++) {
        for (unsigned b = a + 1; b < VELO_OP_COUNT; b++) {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                0, strcmp(velo_op_name(a), velo_op_name(b)),
                "two opcodes share a name");
        }
    }
}

static void
test_count_and_anchors(void)
{
    TEST_ASSERT_EQUAL_UINT(226, (unsigned)VELO_OP_COUNT);
    TEST_ASSERT_EQUAL_UINT(0, (unsigned)VELO_OP_CONST);
    TEST_ASSERT_EQUAL_UINT(225, (unsigned)VELO_OP_BREAK);
    TEST_ASSERT_EQUAL_STRING("CONST", velo_op_name(VELO_OP_CONST));
    TEST_ASSERT_EQUAL_STRING("ADD_INT", velo_op_name(VELO_OP_ADD_INT));
    TEST_ASSERT_EQUAL_STRING("SPAWN", velo_op_name(VELO_OP_SPAWN));
    TEST_ASSERT_EQUAL_STRING("TENSOR_FUSED_BINOP",
                             velo_op_name(VELO_OP_TENSOR_FUSED_BINOP));
    TEST_ASSERT_EQUAL_STRING("HALT", velo_op_name(VELO_OP_HALT));
    TEST_ASSERT_EQUAL_STRING("BREAK", velo_op_name(VELO_OP_BREAK));
}

static void
test_out_of_range_opcode_is_refused(void)
{
    TEST_ASSERT_NULL(velo_op_info((unsigned)VELO_OP_COUNT));
    TEST_ASSERT_NULL(velo_op_info(255));
    TEST_ASSERT_EQUAL_STRING("?", velo_op_name(255));
}

static void
check_effect(velo_opcode_t op, int pops, int pushes, velo_op_arg_kind_t kind)
{
    const velo_op_info_t *info = velo_op_info((unsigned)op);
    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_INT_MESSAGE(pops, info->pops, info->name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(pushes, info->pushes, info->name);
    TEST_ASSERT_EQUAL_INT_MESSAGE((int)kind, info->arg_kind, info->name);
}

static void
test_known_stack_effects(void)
{
    check_effect(VELO_OP_CONST, 0, 1, VELO_OPARG_CONST);
    check_effect(VELO_OP_LOAD, 0, 1, VELO_OPARG_LOCAL);
    check_effect(VELO_OP_STORE, 1, 0, VELO_OPARG_LOCAL);
    check_effect(VELO_OP_DUP, 1, 2, VELO_OPARG_NONE);
    check_effect(VELO_OP_DUP2, 2, 4, VELO_OPARG_NONE);
    check_effect(VELO_OP_ADD_INT, 2, 1, VELO_OPARG_NONE);
    check_effect(VELO_OP_NEG_FLOAT, 1, 1, VELO_OPARG_NONE);
    check_effect(VELO_OP_JUMP, 0, 0, VELO_OPARG_TARGET);
    check_effect(VELO_OP_JUMP_IF_FALSE_BOOL, 1, 0, VELO_OPARG_TARGET);
    check_effect(VELO_OP_SET_INDEX, 3, 0, VELO_OPARG_PACKED);
    check_effect(VELO_OP_RETURN, 1, 0, VELO_OPARG_NONE);
    check_effect(VELO_OP_MAKE_CHAN, VELO_OP_VARIABLE, 1, VELO_OPARG_COUNT);
    check_effect(VELO_OP_COW_VALUE, 1, 1, VELO_OPARG_INDEX);
    check_effect(VELO_OP_TENSOR_INDEX_PEEK, 0, 1, VELO_OPARG_COUNT);
}

static void
test_variable_effects_are_marked_not_guessed(void)
{
    check_effect(VELO_OP_MAKE_LIST, VELO_OP_VARIABLE, 1, VELO_OPARG_COUNT);
    check_effect(VELO_OP_MAKE_TUPLE, VELO_OP_VARIABLE, 1, VELO_OPARG_PACKED);
    check_effect(VELO_OP_CALL, VELO_OP_VARIABLE, 1, VELO_OPARG_INDEX);
    check_effect(VELO_OP_FOR_ITER, VELO_OP_VARIABLE, VELO_OP_VARIABLE,
                 VELO_OPARG_PACKED);
    check_effect(VELO_OP_DOMAIN_OPEN, VELO_OP_VARIABLE, 0, VELO_OPARG_PACKED);
    check_effect(VELO_OP_CHAN_FOR_NEXT, VELO_OP_VARIABLE, VELO_OP_VARIABLE,
                 VELO_OPARG_PACKED);
    check_effect(VELO_OP_BREAK, VELO_OP_VARIABLE, VELO_OP_VARIABLE,
                 VELO_OPARG_INDEX);
    check_effect(VELO_OP_GEN_NEXT, VELO_OP_VARIABLE, VELO_OP_VARIABLE,
                 VELO_OPARG_TARGET);
}

static void
test_fixed_counts_are_small_and_variable_is_only_the_marker(void)
{
    for (unsigned op = 0; op < VELO_OP_COUNT; op++) {
        const velo_op_info_t *info = velo_op_info(op);
        TEST_ASSERT_TRUE_MESSAGE(info->pops == VELO_OP_VARIABLE ||
                                     (info->pops >= 0 && info->pops <= 4),
                                 info->name);
        TEST_ASSERT_TRUE_MESSAGE(info->pushes == VELO_OP_VARIABLE ||
                                     (info->pushes >= 0 && info->pushes <= 4),
                                 info->name);
    }
}

/* Every field of VELO_NATIVE_ARG decodes to what was packed at its limits:
 * a row index past the old 8-bit field (256 .. VELO_NATIVE_INDEX_LIMIT - 1)
 * next to a full argument count and the largest offset, so no field bleeds
 * into its neighbour. */
static void
test_native_operand_round_trips_at_the_field_limits(void)
{
    const int indices[] = {
        0, 1, 63, 64, 255, 256, 511, 512, VELO_NATIVE_INDEX_LIMIT - 1};
    const int argcs[] = {0, 1, VELO_LANG_MAX_ARGS, 0x3F};
    const size_t offsets[] = {0, 1, 0x7FFF, 0xFFFF};
    for (size_t i = 0; i < sizeof indices / sizeof indices[0]; i++) {
        for (size_t a = 0; a < sizeof argcs / sizeof argcs[0]; a++) {
            for (size_t o = 0; o < sizeof offsets / sizeof offsets[0]; o++) {
                int32_t arg = VELO_NATIVE_ARG(offsets[o], indices[i], argcs[a]);
                TEST_ASSERT_EQUAL_INT(indices[i], VELO_NATIVE_INDEX(arg));
                TEST_ASSERT_EQUAL_INT(argcs[a], VELO_NATIVE_ARGC(arg));
                TEST_ASSERT_EQUAL_size_t(offsets[o], VELO_NATIVE_OFFSET(arg));
            }
        }
    }
}

/* Whether @p ch holds a CALL_NATIVE of row @p index with @p argc arguments. */
static bool
chunk_calls_native(const velo_chunk_t *ch, int index, int argc)
{
    for (size_t i = 0; i < ch->count; i++) {
        if (ch->code[i].op == (uint8_t)VELO_OP_CALL_NATIVE &&
            VELO_NATIVE_INDEX(ch->code[i].arg) == index &&
            VELO_NATIVE_ARGC(ch->code[i].arg) == argc) {
            return true;
        }
    }
    return false;
}

/* A program calling registry rows whose index reaches past the 6-bit argc
 * field (`chr`, `char`) and `min` at VELO_LANG_MAX_ARGS: the compiled calls
 * name those rows and counts, and the VM runs them to the right value. The
 * indices past 255 are pinned by the round-trip test above. */
static void
test_native_calls_reach_the_late_rows_and_the_full_arity(void)
{
    int chr_row = velo_lang_native_find("chr", 3);
    int char_row = velo_lang_native_find("char", 4);
    int min_row = velo_lang_native_find("min", 3);
    TEST_ASSERT_TRUE(chr_row >= 0 && char_row >= 0 && min_row >= 0);

    char *src = velo_case("native_rows", "late_rows_and_full_arity");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_program_t out;
    velo_lang_eval_diag_t diag;
    memset(&diag, 0, sizeof diag);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &out, &diag), diag.msg);

    const velo_chunk_t *main_chunk = NULL;
    for (size_t i = 0; i < out.count; i++) {
        const velo_lang_function_t *f = &out.functions[i];
        if (f->name_len == 4 && memcmp(f->name, "main", 4) == 0) {
            main_chunk = &f->chunk;
        }
    }
    TEST_ASSERT_NOT_NULL(main_chunk);
    TEST_ASSERT_TRUE(chunk_calls_native(main_chunk, chr_row, 1));
    TEST_ASSERT_TRUE(chunk_calls_native(main_chunk, char_row, 1));
    TEST_ASSERT_TRUE(
        chunk_calls_native(main_chunk, min_row, VELO_LANG_MAX_ARGS));

    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_vm_run(&out, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(6509, v.as.i); /* ord('A') * 100 + min(..., 9) */

    velo_lang_program_free(&out);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_opcode_has_a_nonempty_name_and_doc);
    RUN_TEST(test_opcode_names_are_unique);
    RUN_TEST(test_count_and_anchors);
    RUN_TEST(test_out_of_range_opcode_is_refused);
    RUN_TEST(test_known_stack_effects);
    RUN_TEST(test_variable_effects_are_marked_not_guessed);
    RUN_TEST(test_fixed_counts_are_small_and_variable_is_only_the_marker);
    RUN_TEST(test_native_operand_round_trips_at_the_field_limits);
    RUN_TEST(test_native_calls_reach_the_late_rows_and_the_full_arity);
    return UNITY_END();
}
