/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Jukka-Pekka Iivonen
 *
 * The bytecode kind walker and the Debug shadow-kind lane (gitea #72
 * S4b/S4c, velo/lang/vm_kinds.h): the proof over a clean program, and the
 * TEETH -- each column the walker reads (a constant's kind, a local row's
 * kind, a result-kind row) corrupted after the compile and the finding
 * expected; the lane's per-pc map corrupted and the run's mismatch counted
 * (VELO_VM_KINDS_LANE=report, set before the first dispatch; the lane
 * exists in a Debug build only, so that pin is ignored in Release). A kind
 * disagreement S4d would turn into a silent wrong value must be a WALKER
 * finding here in any build type -- the Debug abort is the same check with
 * a louder verdict.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/bytecode.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/lang/vm_kinds.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "test_helpers.h" /* velo_open_memstream (the walker report) */
#include "unity.h"

void
setUp(void)
{
    velo_scheduler_reset_ids();
    velo_lang_vm_kinds_lane_reset();
}

void
tearDown(void)
{
}

/* A compiled program plus what it borrows (the AST and the checker's type
 * arena outlive the program, as velo_lang_run_vm keeps them). */
typedef struct {
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t program;
} fixture_t;

static void
fixture_compile(fixture_t *f, const char *src)
{
    memset(f, 0, sizeof *f);
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &f->toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&f->toks, &f->prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(f->prog, &diag, &f->types));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(f->prog, &f->program, &diag),
        diag.msg);
}

static void
fixture_free(fixture_t *f)
{
    velo_lang_program_free(&f->program);
    velo_lang_typeinfo_free(f->types);
    velo_ast_free(f->prog);
    velo_token_list_destroy(&f->toks);
}

static velo_chunk_t *
fixture_main(fixture_t *f)
{
    for (size_t i = 0; i < f->program.count; i++) {
        velo_lang_function_t *fn = &f->program.functions[i];
        if (fn->name_len == 4 && memcmp(fn->name, "main", 4) == 0) {
            return &fn->chunk;
        }
    }
    TEST_FAIL_MESSAGE("no main");
    return NULL;
}

/* The pc of the first instruction with opcode @p op in @p ch, or -1. */
static int
first_op(const velo_chunk_t *ch, velo_opcode_t op)
{
    for (size_t i = 0; i < ch->count; i++) {
        if (ch->code[i].op == (uint8_t)op) {
            return (int)i;
        }
    }
    return -1;
}

static const char *const k_sum_src = "\"\"\"m\"\"\"\n"
                                     "task main() -> int:\n"
                                     "    \"\"\"d\"\"\"\n"
                                     "    xs: List[int] = [1, 2, 3]\n"
                                     "    mut total: int = 0\n"
                                     "    for x in xs:\n"
                                     "        total = total + x\n"
                                     "    return total + xs[0]\n";

/* gitea #846: the walk runs in every compile, and two heap blocks per
 * instruction were most of the compile of a long body. */
void
test_walker_state_blocks_do_not_follow_the_instruction_count(void)
{
    enum { STMTS = 2000 };
    size_t cap = (size_t)STMTS * 16 + 128;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t off = (size_t)snprintf(src, cap,
                                  "\"\"\"m\"\"\"\ntask main() -> int:\n"
                                  "    \"\"\"d\"\"\"\n    t: int = 0\n");
    for (int i = 0; i < STMTS; i++) {
        off += (size_t)snprintf(src + off, cap - off, "    t += 1\n");
    }
    snprintf(src + off, cap - off, "    return t\n");

    fixture_t f;
    fixture_compile(&f, src);
    const velo_chunk_t *ch = fixture_main(&f);
    TEST_ASSERT_GREATER_OR_EQUAL_size_t(STMTS, ch->count);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    TEST_ASSERT_GREATER_THAN_size_t(0, velo_lang_vm_kinds_state_blocks());
    TEST_ASSERT_LESS_THAN_size_t(ch->count / 100,
                                 velo_lang_vm_kinds_state_blocks());
    fixture_free(&f);
    free(src);
}

void
test_walker_clean_program_has_no_findings(void)
{
    fixture_t f;
    fixture_compile(&f, k_sum_src);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    /* The map was written by the compile (a Debug build) or by this verify
     * when asked: every reached pc has a depth byte. */
    velo_chunk_t *ch = fixture_main(&f);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, true, NULL));
    TEST_ASSERT_NOT_NULL(ch->kind_map);
    TEST_ASSERT_TRUE(ch->kind_map_width >= 1);
    TEST_ASSERT_NOT_EQUAL(VELO_VM_KIND_MAP_UNREACHED, ch->kind_map[0]);
    fixture_free(&f);
}

void
test_walker_bites_on_a_wrong_const_kind(void)
{
    fixture_t f;
    fixture_compile(&f, k_sum_src);
    velo_chunk_t *ch = fixture_main(&f);
    /* `mut total: int = 0`: the 0 is a constant an ADD_INT later consumes.
     * Claim it is a float. */
    bool found = false;
    for (size_t i = 0; i < ch->nconsts; i++) {
        if (ch->const_kinds[i] == VELO_LT_INT) {
            ch->const_kinds[i] = VELO_LT_FLOAT;
            found = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL) >
                     0);
    fixture_free(&f);
}

void
test_walker_bites_on_a_wrong_local_kind(void)
{
    fixture_t f;
    fixture_compile(&f, k_sum_src);
    velo_chunk_t *ch = fixture_main(&f);
    /* `total` is an int row: claim it holds a str; its STORE of an int
     * and its LOAD into ADD_INT both disagree. */
    bool found = false;
    for (size_t i = 0; i < ch->nlocals; i++) {
        if (ch->locals[i].len == 5 &&
            memcmp(ch->locals[i].name, "total", 5) == 0) {
            TEST_ASSERT_EQUAL_UINT(VELO_LT_INT, ch->locals[i].slot_kind);
            ch->locals[i].slot_kind = VELO_LT_STRING;
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL) >
                     0);
    fixture_free(&f);
}

void
test_walker_bites_on_a_wrong_result_kind_row(void)
{
    fixture_t f;
    fixture_compile(&f, k_sum_src);
    velo_chunk_t *ch = fixture_main(&f);
    /* `xs[0]`: INDEX's element kind is the compiler's row (int, consumed by
     * ADD_INT). Claim it pushes a str. */
    int at = first_op(ch, VELO_OP_INDEX);
    TEST_ASSERT_TRUE(at >= 0);
    bool found = false;
    for (size_t i = 0; i < ch->nrkinds; i++) {
        if (ch->rkinds[i].at == (uint32_t)at) {
            TEST_ASSERT_EQUAL_UINT(VELO_LT_INT, ch->rkinds[i].kind);
            ch->rkinds[i].kind = VELO_LT_STRING;
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL) >
                     0);
    fixture_free(&f);
}

void
test_walker_bites_on_a_wrong_parameter_kind(void)
{
    /* A parameter has TWO columns, its row (the lane's and the debugger's)
     * and its param type (a CALL's argument check): corrupt the row, and the
     * walker's entry cross-check reports the disagreement. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task twice(n: int) -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    return n * 2\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    return twice(21)\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    bool found = false;
    for (size_t i = 0; i < f.program.count; i++) {
        velo_lang_function_t *fn = &f.program.functions[i];
        if (fn->name_len == 5 && memcmp(fn->name, "twice", 5) == 0) {
            TEST_ASSERT_EQUAL_size_t(1, fn->chunk.nparam_types);
            fn->chunk.locals[0].slot_kind = VELO_LT_STRING;
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL) >
                     0);
    fixture_free(&f);
}

void
test_walker_bites_on_a_wrong_call_argument(void)
{
    /* The CALL's argument check reads the callee's param_types: point
     * `twice`'s parameter type at a str type (main's `s` local has one) and
     * the int argument main pushes is the finding. Its row follows the
     * type, so the entry cross-check stays silent; `twice`'s `print(n)` is
     * the one OTHER consumer of `n` by kind (a printed value is popped at
     * its print_types kind since gitea #72 S4d: int, against the row's
     * str), so the count is exactly two. Teeth-checked: with w_pop_args
     * popping unchecked the CALL finding is gone and this fails. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task twice(n: int) -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    print(n)\n"
                        "    return 1\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    s: str = \"x\"\n"
                        "    print(s)\n"
                        "    return twice(21)\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    const velo_lang_type_t *str_type = NULL;
    velo_chunk_t *mainc = fixture_main(&f);
    for (size_t i = 0; i < mainc->nlocals; i++) {
        if (mainc->locals[i].len == 1 && mainc->locals[i].name[0] == 's') {
            str_type = mainc->locals[i].type;
        }
    }
    TEST_ASSERT_NOT_NULL(str_type);
    bool found = false;
    for (size_t i = 0; i < f.program.count; i++) {
        velo_lang_function_t *fn = &f.program.functions[i];
        if (fn->name_len == 5 && memcmp(fn->name, "twice", 5) == 0) {
            TEST_ASSERT_EQUAL_size_t(1, fn->chunk.nparam_types);
            fn->chunk.param_types[0] = str_type;
            /* The row follows the type (the two columns must agree, or the
             * entry cross-check would be the finding instead). */
            fn->chunk.locals[0].slot_kind = VELO_LT_STRING;
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_EQUAL_size_t(
        2, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    fixture_free(&f);
}

void
test_walker_bites_on_a_wrong_dict_get_default(void)
{
    /* DICT_GET's default IS its result on the missing-key path: the rule
     * consumes it at the result's kind. Claim the result is a str: the
     * float default (widened by the checker) and the consumer disagree. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task main() -> float:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    d: Dict[str, float] = {\"a\": 1.5}\n"
                        "    return d.get(\"b\", 2) + 0.5\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    velo_chunk_t *ch = fixture_main(&f);
    int at = first_op(ch, VELO_OP_DICT_GET);
    TEST_ASSERT_TRUE(at >= 0);
    bool found = false;
    for (size_t i = 0; i < ch->nrkinds; i++) {
        if (ch->rkinds[i].at == (uint32_t)at) {
            TEST_ASSERT_EQUAL_UINT(VELO_LT_FLOAT, ch->rkinds[i].kind);
            ch->rkinds[i].kind = VELO_LT_STRING;
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL) >
                     0);
    /* And the run itself is the widened value: 2.5, not the int's bits. */
    fixture_free(&f);
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task main() -> float:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    d: Dict[str, float] = {\"a\": 1.5}\n"
                        "    return d.get(\"b\", 2) + 0.5\n");
    velo_lang_cell_t out = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_vm_run(&f.program, "main", &out, NULL, NULL));
    /* As BITS (this Unity build has no double support): 2.5 exactly. */
    TEST_ASSERT_TRUE(out.as.f == 2.5);
    fixture_free(&f);
}

void
test_unreachable_opcode_faults(void)
{
    /* A hand-built chunk: UNREACHABLE at pc 0 is a runtime fault, never a
     * silent continuation (DEC-72-S4-5). */
    velo_chunk_t ch;
    memset(&ch, 0, sizeof ch);
    velo_instr_t code[2] = {{.op = VELO_OP_UNREACHABLE, .arg = 0},
                            {.op = VELO_OP_HALT, .arg = 0}};
    ch.code = code;
    ch.count = 2;
    ch.cap = 2;
    ch.eu_ioerror = -1;
    ch.eu_valueerror = -1;
    ch.eu_timeouterror = -1;
    ch.eu_tlserror = -1;
    velo_lang_eval_diag_t diag = {0};
    velo_lang_cell_t out = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          velo_lang_vm_exec(&ch, &out, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "total match"));
}

void
test_walker_unchecked_budget_over_the_typed_shapes(void)
{
    /* The shapes S4b taught the compiler to type -- a nested struct pattern,
     * a nested tuple pattern, a `_` sub-pattern, a typed lambda's
     * parameter, dict.get's default -- leave NO unknown producer: the
     * budget is zero. A regression that turns one of them back into ANY
     * is invisible to the walker and the lane alike, so this is the pin
     * that sees it. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "struct P:\n"
                        "    x: int\n"
                        "    y: int\n"
                        "\n"
                        "struct Box:\n"
                        "    p: P\n"
                        "    tag: str\n"
                        "\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    b = Box(P(1, 2), \"t\")\n"
                        "    mut r: int = 0\n"
                        "    match b:\n"
                        "        case Box(P(a, _), _):\n"
                        "            r = r + a\n"
                        "    t: Tuple[int, Tuple[int, str]] = (1, (2, \"s\"))\n"
                        "    match t:\n"
                        "        case (u, (v, _)):\n"
                        "            r = r + u + v\n"
                        "    f: (int) -> int = lambda q: q + 1\n"
                        "    r = r + f(3)\n"
                        "    d: Dict[str, float] = {\"a\": 1.5}\n"
                        "    z: float = d.get(\"b\", 2)\n"
                        "    print(r, z)\n"
                        "    return r\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_vm_kinds_unchecked());
    velo_lang_cell_t out = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_vm_run(&f.program, "main", &out, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(8, out.as.i);
    fixture_free(&f);
}

void
test_checker_refuses_retyping_a_local_a_defer_reads(void)
{
    /* Two parks share one cancel landing (the Domain's defer). Between
     * them `x`, an inferred int, was RETYPED to a float while the defer
     * body was checked when x was an int: its `x + 1` is an ADD_INT, and a
     * cancel at the second park ran it on a float's bits. The walker used
     * to be the only thing that saw this (every park merged into the
     * landing, int joining float to MIXED); gitea #690 moved the catch to
     * the CHECKER, which now refuses the retype, so this program never
     * reaches the compiler or the walker. */
    const char *src = "\"\"\"m\"\"\"\nimport time\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut x = 1\n"
                      "    with Domain() as d:\n"
                      "        defer:\n"
                      "            print(x + 1)\n"
                      "        time.sleep(1ms)\n"
                      "        x = x / 2\n"
                      "        time.sleep(1ms)\n"
                      "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_typecheck_types(prog, &diag, &types));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "cannot retype 'x' from int to float"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_walker_merges_parks_into_a_shared_landing_with_new_rows(void)
{
    /* Two parks share one cancel landing (the Domain's defer). Between
     * them `x`, an inferred int, is RETYPED to a float. Since gitea #72
     * S4d a retype is a NEW ROW (DEC-72-S4-8), so x has two rows and the
     * walk over both parks' states into the shared landing is CLEAN (a
     * finding would mean a park's state was dropped or a row reused).
     * The defer reads `y`, not x: reading a retyped local in a defer is
     * refused by the checker since gitea #690 (pinned above). */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\nimport time\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    mut x = 1\n"
                        "    mut y = 1\n"
                        "    with Domain() as d:\n"
                        "        defer:\n"
                        "            print(y + 1)\n"
                        "        time.sleep(1ms)\n"
                        "        x = x / 2\n"
                        "        time.sleep(1ms)\n"
                        "    return 0\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    /* The two rows: x's int row, then its float row (a fresh slot). */
    velo_chunk_t *ch = fixture_main(&f);
    int rows = 0;
    for (size_t i = 0; i < ch->nlocals; i++) {
        if (ch->locals[i].len == 1 && ch->locals[i].name[0] == 'x') {
            rows++;
        }
    }
    TEST_ASSERT_EQUAL_INT(2, rows);
    fixture_free(&f);
}

void
test_retype_restore_reuses_the_class_row(void)
{
    /* gitea #769: `v` retyped str then BACK to int has two rows, not three
     * -- the restore writes the int row the name already has
     * (local_get_class), because every later int read of `v` resolves to
     * the newest int row, and a second one was never written on the paths
     * that skipped it (the lane aborted on the `acc += v` past the
     * `continue`; Release read a zero). The absolute-value rows are
     * 29_retype_restore.velo's; this pins the row rule itself. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    mut v = 4\n"
                        "    mut acc: int = 0\n"
                        "    for j in range(3):\n"
                        "        v += j\n"
                        "        if j == 1:\n"
                        "            v = \"s\"\n"
                        "            v = 3\n"
                        "            continue\n"
                        "        acc += v\n"
                        "    return acc + v\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    velo_chunk_t *ch = fixture_main(&f);
    int rows = 0;
    for (size_t i = 0; i < ch->nlocals; i++) {
        if (ch->locals[i].len == 1 && ch->locals[i].name[0] == 'v') {
            rows++;
        }
    }
    TEST_ASSERT_EQUAL_INT(2, rows);
    fixture_free(&f);
}

/* ---- the definitely-written dataflow (gitea #778) -------------------- */

/* The verify's report as a string (the caller frees it). */
static char *
verify_report(fixture_t *f, size_t *findings)
{
    char *buf = NULL;
    size_t sz = 0;
    FILE *cap = velo_open_memstream(&buf, &sz);
    TEST_ASSERT_NOT_NULL(cap);
    *findings = velo_lang_vm_kinds_verify(&f->program, NULL, false, cap);
    velo_close_memstream(cap, &buf, &sz);
    TEST_ASSERT_NOT_NULL(buf);
    return buf;
}

/* The row of @p name (the first one) in @p ch, or -1. */
static int
row_of(const velo_chunk_t *ch, const char *name)
{
    size_t len = strlen(name);
    for (size_t i = 0; i < ch->nlocals; i++) {
        if (ch->locals[i].len == len &&
            memcmp(ch->locals[i].name, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Turn the FIRST `STORE <row>` of @p ch into a POP: the same stack effect
 * (a one-slot row), so the kinds stay clean and only the WRITE is gone. */
static void
drop_first_store(velo_chunk_t *ch, int row)
{
    for (size_t i = 0; i < ch->count; i++) {
        if (ch->code[i].op == (uint8_t)VELO_OP_STORE &&
            ch->code[i].arg == row) {
            ch->code[i].op = (uint8_t)VELO_OP_POP;
            ch->code[i].arg = 0;
            return;
        }
    }
    TEST_FAIL_MESSAGE("no STORE of the row");
}

static const char *const k_join_src = "\"\"\"m\"\"\"\n"
                                      "task main(args: List[str]) -> int:\n"
                                      "    \"\"\"d\"\"\"\n"
                                      "    mut x: int = 0\n"
                                      "    if len(args) > 1:\n"
                                      "        x = 5\n"
                                      "    return x\n";

void
test_written_must_on_every_path_is_clean(void)
{
    /* x is written before the `if` and again in one arm; both arms reach
     * the read written, and so does every iteration of a loop that reads
     * then rewrites -- the positive half: 0 findings. */
    fixture_t f;
    fixture_compile(&f, k_join_src);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    fixture_free(&f);
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task main(args: List[str]) -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    mut x: int\n"
                        "    if len(args) > 1:\n"
                        "        x = 5\n"
                        "    else:\n"
                        "        x = 6\n"
                        "    return x\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    fixture_free(&f);
}

void
test_written_maybe_unwritten_at_a_join_is_a_finding(void)
{
    /* Drop x's initialising STORE: x is now written on the `if` arm only,
     * so the read after the join is reached unwritten on the other path
     * (the meet is the INTERSECTION) -- exactly #769's shape, which reads
     * zero in Release. */
    fixture_t f;
    fixture_compile(&f, k_join_src);
    velo_chunk_t *ch = fixture_main(&f);
    int x = row_of(ch, "x");
    TEST_ASSERT_TRUE(x >= 0);
    drop_first_store(ch, x);
    size_t n = 0;
    char *rep = verify_report(&f, &n);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1, n, rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "not written on every path"), rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "(x, a int row)"), rep);
    free(rep);
    fixture_free(&f);
}

void
test_written_back_edge_does_not_write_the_first_iteration(void)
{
    /* The loop reads x, then writes it: with the initialiser dropped the
     * back edge carries x written, but the ENTRY edge does not, and the
     * meet at the loop head keeps it unwritten -- the fixpoint must not
     * let the second iteration's state answer for the first. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    mut x: int = 0\n"
                        "    mut total: int = 0\n"
                        "    for i in range(3):\n"
                        "        total = total + x\n"
                        "        x = i\n"
                        "    return total\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    velo_chunk_t *ch = fixture_main(&f);
    int x = row_of(ch, "x");
    TEST_ASSERT_TRUE(x >= 0);
    drop_first_store(ch, x);
    size_t n = 0;
    char *rep = verify_report(&f, &n);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1, n, rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "(x, a int row)"), rep);
    free(rep);
    fixture_free(&f);
}

void
test_written_exempts_parameters_and_captures(void)
{
    /* Exemption (a), the leading rows bound by the caller: a task's
     * parameters -- a bare one and a CELL one (a sum: its HI twin is a
     * leading row too) -- and a lambda's captures then parameters. None
     * is ever STOREd in the body, every one is read: 0 findings. */
    fixture_t f;
    fixture_compile(&f, "\"\"\"m\"\"\"\n"
                        "struct A:\n"
                        "    v: int\n"
                        "struct B:\n"
                        "    w: int\n"
                        "type AB = A | B\n"
                        "task pick(n: int, s: AB) -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    match s:\n"
                        "        case A(v):\n"
                        "            return n + v\n"
                        "        case B(w):\n"
                        "            return n + w\n"
                        "    return 0\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    k: int = 3\n"
                        "    f: (int) -> int = lambda y: y + k\n"
                        "    return pick(f(1), A(2))\n");
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    /* And the exemption is the param_slots count, not a blanket: claim
     * `pick` and the lambda have no leading rows, and every read of a
     * parameter or a capture is a finding. */
    bool found = false;
    int lambdas = 0;
    for (size_t i = 0; i < f.program.count; i++) {
        velo_lang_function_t *fn = &f.program.functions[i];
        bool is_pick = fn->name_len == 4 && memcmp(fn->name, "pick", 4) == 0;
        bool is_main = fn->name_len == 4 && memcmp(fn->name, "main", 4) == 0;
        if (is_pick) {
            TEST_ASSERT_EQUAL_size_t(3, fn->chunk.param_slots);
        } else if (!is_main) {
            /* the lambda: its capture k, then its parameter y */
            TEST_ASSERT_EQUAL_size_t(2, fn->chunk.param_slots);
            lambdas++;
        }
        if (!is_main) {
            fn->chunk.param_slots = 0;
            fn->chunk.nparam_types = 0; /* the entry cross-check follows */
            found = found || is_pick;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_EQUAL_INT(1, lambdas);
    size_t n = 0;
    char *rep = verify_report(&f, &n);
    TEST_ASSERT_TRUE_MESSAGE(n >= 4, rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "(n, a int row)"), rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "(k, a int row)"), rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "(y, a int row)"), rep);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rep, "(s, a sum row)"), rep);
    free(rep);
    fixture_free(&f);
}

void
test_kind_admits_table(void)
{
    /* The compatibility rule, ONE copy (velo_lang_vm_kind_admits). */
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_INT));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_ENUM));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_CHAR, VELO_LT_INT));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_LIST, VELO_LT_TUPLE));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_STRING, VELO_LT_BYTES));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_STRUCT, VELO_LT_NONE));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_FUNC, VELO_LT_NONE));
    /* WIDTH IS STRICT (gitea #72 S4d): a cell consumer takes any cell (the
     * pair carries the tag), never a bare value (it needs its WIDEN), and
     * ANY is the ANY cell, not top. */
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_ERRUNION, VELO_LT_SUM));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_ANY, VELO_LT_ERRUNION));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_SUM, VELO_VM_KIND_CELL));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_ERRUNION, VELO_LT_INT));
    TEST_ASSERT_FALSE(
        velo_lang_vm_kind_admits(VELO_LT_SUM, VELO_VM_KIND_MIXED));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_ANY, VELO_LT_FLOAT));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_FLOAT, VELO_LT_ANY));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_SUM, VELO_VM_KIND_HI));
    TEST_ASSERT_TRUE(
        velo_lang_vm_kind_admits(VELO_VM_KIND_GEN, VELO_VM_KIND_GEN));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_FLOAT));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_BOOL));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_NONE));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_ERRUNION));
    TEST_ASSERT_FALSE(
        velo_lang_vm_kind_admits(VELO_LT_STRUCT, VELO_VM_KIND_MIXED));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_VM_KIND_GEN));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_VM_KIND_GEN, VELO_LT_LIST));
    TEST_ASSERT_EQUAL_STRING("int", velo_lang_vm_kind_name(VELO_LT_INT));
    TEST_ASSERT_EQUAL_STRING("gen", velo_lang_vm_kind_name(VELO_VM_KIND_GEN));
    /* An `@extern` handle is its OWN bare kind (gitea #752): one slot, the
     * foreign pointer, whose NULL is None -- never a velo struct, and never
     * the ANY cell it rode before (a cell consumer would need its WIDEN). */
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_HANDLE, VELO_LT_HANDLE));
    TEST_ASSERT_TRUE(velo_lang_vm_kind_admits(VELO_LT_HANDLE, VELO_LT_NONE));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_HANDLE, VELO_LT_STRUCT));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_STRUCT, VELO_LT_HANDLE));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_ANY, VELO_LT_HANDLE));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_HANDLE, VELO_LT_ANY));
    TEST_ASSERT_FALSE(velo_lang_vm_kind_admits(VELO_LT_INT, VELO_LT_HANDLE));
    TEST_ASSERT_EQUAL_STRING("handle", velo_lang_vm_kind_name(VELO_LT_HANDLE));
}

/* An `@extern` handle in a local, a List and a struct field, passed back to
 * an extern and null-tested (gitea #752). Compiled only: no extern runs. */
static const char *const k_handle_src =
    "\"\"\"m\"\"\"\n"
    "@extern[header=\"<string.h>\", name=\"char *\"]\n"
    "struct CStr\n"
    "\n"
    "@extern[header=\"<string.h>\", name=\"strchr\", lib=\"c\"]\n"
    "task c_strchr(s: str, c: i32) -> CStr\n"
    "\n"
    "@extern[header=\"<string.h>\", name=\"strlen\", lib=\"c\"]\n"
    "task c_strlen(p: CStr) -> int\n"
    "\n"
    "struct Held:\n"
    "    p: CStr\n"
    "\n"
    "task main() -> int:\n"
    "    \"\"\"d\"\"\"\n"
    "    h: CStr = c_strchr(\"hello\", 108)\n"
    "    xs: List[CStr] = [h]\n"
    "    w: Held = Held(xs[0])\n"
    "    if w.p == None:\n"
    "        return 0\n"
    "    return c_strlen(h)\n";

/* Mis-kind the handle local `h` as @p wrong and expect a walker finding. */
static void
handle_row_miskinded_bites(velo_vm_kind_t wrong)
{
    fixture_t f;
    fixture_compile(&f, k_handle_src);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL));
    velo_chunk_t *ch = fixture_main(&f);
    bool found = false;
    for (size_t i = 0; i < ch->nlocals; i++) {
        if (ch->locals[i].len == 1 && ch->locals[i].name[0] == 'h') {
            TEST_ASSERT_EQUAL_UINT(VELO_LT_HANDLE, ch->locals[i].slot_kind);
            ch->locals[i].slot_kind = wrong;
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_verify(&f.program, NULL, false, NULL) >
                     0);
    fixture_free(&f);
}

/* THE HANDLE ROW (gitea #752): a handle rides its own bare HANDLE slot in
 * a local, a List element and a struct field, and the walk proves it clean;
 * the same row mis-kinded as the ANY cell it used to be (a width finding:
 * the extern call's argument and the List store read one slot) or as a
 * velo STRUCT (a class finding: the extern argument is a HANDLE) bites. */
void
test_walker_handle_rows_are_bare_and_mis_kinds_bite(void)
{
    handle_row_miskinded_bites(VELO_LT_ANY);
    handle_row_miskinded_bites(VELO_LT_STRUCT);
}

void
test_lane_counts_a_map_mismatch(void)
{
#ifdef NDEBUG
    TEST_IGNORE_MESSAGE("the shadow-kind lane is a Debug-build check");
#else
    /* The lane's teeth: corrupt the map's claim about the slot CONST 0
     * pushes (an int) to float, run, and the dispatch loop's check counts
     * the mismatch at the very next pc (report mode, set in main). */
    fixture_t f;
    fixture_compile(&f, k_sum_src);
    velo_chunk_t *ch = fixture_main(&f);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, true, NULL));
    TEST_ASSERT_NOT_NULL(ch->kind_map);
    int at = first_op(ch, VELO_OP_CONST);
    TEST_ASSERT_TRUE(at >= 0);
    size_t w = ch->kind_map_width;
    uint8_t *row = ch->kind_map + (size_t)(at + 1) * w;
    TEST_ASSERT_TRUE(row[0] >= 1); /* the pushed constant is live there */
    TEST_ASSERT_EQUAL_UINT(VELO_LT_INT, row[row[0]]);
    row[row[0]] = VELO_LT_FLOAT;
    velo_lang_cell_t out = velo_lang_cell_none();
    velo_lang_vm_kinds_lane_reset();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_vm_run(&f.program, "main", &out, NULL, NULL));
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_lane_findings() > 0);
    fixture_free(&f);
#endif
}

/* A sum local: LOAD_W / STORE_W / MATCH_TYPE (wide) over a two-slot cell. */
static const char *const k_wide_src = "\"\"\"m\"\"\"\n"
                                      "struct A:\n    x: int\n"
                                      "struct B:\n    y: int\n"
                                      "type S = A | B\n"
                                      "task mk(n: int) -> S:\n"
                                      "    \"\"\"d\"\"\"\n"
                                      "    if n > 0:\n        return A(n)\n"
                                      "    return B(n)\n"
                                      "task main() -> int:\n"
                                      "    \"\"\"d\"\"\"\n"
                                      "    s: S = mk(1)\n"
                                      "    match s:\n"
                                      "        case A(x):\n"
                                      "            return x\n"
                                      "        case _:\n"
                                      "            return 0\n";

void
test_lane_counts_a_width_mismatch(void)
{
#ifdef NDEBUG
    TEST_IGNORE_MESSAGE("the shadow-kind lane is a Debug-build check");
#else
    /* The lane's WIDTH teeth (gitea #72 S4d, the X plants' permanent pin):
     * after the first LOAD_W a two-slot cell is live; claim one slot fewer
     * in the map and the dispatch loop counts the depth mismatch. */
    fixture_t f;
    fixture_compile(&f, k_wide_src);
    velo_chunk_t *ch = fixture_main(&f);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, true, NULL));
    TEST_ASSERT_NOT_NULL(ch->kind_map);
    int at = first_op(ch, VELO_OP_LOAD_W);
    TEST_ASSERT_TRUE(at >= 0);
    size_t w = ch->kind_map_width;
    uint8_t *row = ch->kind_map + (size_t)(at + 1) * w;
    TEST_ASSERT_TRUE(row[0] >= 2); /* the pair is live there */
    TEST_ASSERT_EQUAL_UINT(VELO_VM_KIND_HI, row[row[0]]);
    row[0] -= 1;
    velo_lang_cell_t out = velo_lang_cell_none();
    velo_lang_vm_kinds_lane_reset();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_vm_run(&f.program, "main", &out, NULL, NULL));
    TEST_ASSERT_TRUE(velo_lang_vm_kinds_lane_findings() > 0);
    fixture_free(&f);
#endif
}

/* `for v in ch`: CHAN_FOR_NEXT + its JUMP_IF_FALSE_BOOL (the GUARD row). */
static const char *const k_chanfor_src =
    "\"\"\"m\"\"\"\n"
    "task producer(ch: Chan[int]):\n    \"\"\"d\"\"\"\n"
    "    send(ch, 1)\n    send(ch, 2)\n    close(ch)\n"
    "task main() -> int:\n    \"\"\"d\"\"\"\n"
    "    ch: Chan[int] = Chan()\n    mut s: int = 0\n"
    "    with Domain() as d:\n        spawn producer(ch) inside d\n"
    "        for v in ch:\n            s = s + v\n"
    "    return s\n";

void
test_lane_checks_chan_for_next_flag(void)
{
#ifdef NDEBUG
    TEST_IGNORE_MESSAGE("the shadow-kind lane is a Debug-build check");
#else
    /* CHAN_FOR_NEXT's flag branch is a two-shape GUARD row (the span depth
     * differs per edge), so the loop top checks only the FLAG's stamp there
     * (gitea #72 S4d, plant D3's permanent pin). Call the check directly
     * with a hand-built span: a None-stamped top is a finding, a bool is
     * not. */
    fixture_t f;
    fixture_compile(&f, k_chanfor_src);
    velo_chunk_t *ch = fixture_main(&f);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, true, NULL));
    TEST_ASSERT_NOT_NULL(ch->kind_map);
    int at = first_op(ch, VELO_OP_CHAN_FOR_NEXT);
    TEST_ASSERT_TRUE(at >= 0 && (size_t)at + 1 < ch->count);
    size_t pc = (size_t)at + 1;
    TEST_ASSERT_EQUAL_UINT(VELO_OP_JUMP_IF_FALSE_BOOL, ch->code[pc].op);
    TEST_ASSERT_EQUAL_UINT(VELO_VM_KIND_MAP_GUARD,
                           ch->kind_map[pc * ch->kind_map_width]);
    uint8_t lstamps[256] = {0};
    int64_t locals[256] = {0}; /* [0] is the written-bitmap word */
    uint8_t bad[1] = {(uint8_t)VELO_LT_NONE};
    uint8_t good[1] = {(uint8_t)VELO_LT_BOOL};
    velo_lang_vm_kinds_lane_reset();
    velo_lang_vm_kinds_lane_check(ch, pc, bad, 1, lstamps, &locals[1]);
    TEST_ASSERT_EQUAL_size_t(1, velo_lang_vm_kinds_lane_findings());
    velo_lang_vm_kinds_lane_reset();
    velo_lang_vm_kinds_lane_check(ch, pc, good, 1, lstamps, &locals[1]);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_vm_kinds_lane_findings());
    fixture_free(&f);
#endif
}

void
test_lane_is_silent_on_a_clean_run(void)
{
    fixture_t f;
    fixture_compile(&f, k_sum_src);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_lang_vm_kinds_verify(&f.program, NULL, true, NULL));
    velo_lang_cell_t out = velo_lang_cell_none();
    velo_lang_vm_kinds_lane_reset();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_vm_run(&f.program, "main", &out, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(7, out.as.i);
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_vm_kinds_lane_findings());
    fixture_free(&f);
}

int
main(void)
{
    /* Report mode BEFORE the first dispatch: the lane reads it once. The
     * compile-time walk reports too (no abort), so a fixture WITH a finding
     * (the shared-landing pin) compiles and the test reads the count. */
#if defined(_WIN32)
    (void)_putenv_s("VELO_VM_KINDS_LANE", "report");
    (void)_putenv_s("VELO_VM_KINDS", "report");
#else
    (void)setenv("VELO_VM_KINDS_LANE", "report", 1);
    (void)setenv("VELO_VM_KINDS", "report", 1);
#endif
    UNITY_BEGIN();
    RUN_TEST(test_walker_state_blocks_do_not_follow_the_instruction_count);
    RUN_TEST(test_walker_clean_program_has_no_findings);
    RUN_TEST(test_walker_bites_on_a_wrong_const_kind);
    RUN_TEST(test_walker_bites_on_a_wrong_local_kind);
    RUN_TEST(test_walker_bites_on_a_wrong_result_kind_row);
    RUN_TEST(test_walker_bites_on_a_wrong_parameter_kind);
    RUN_TEST(test_walker_bites_on_a_wrong_call_argument);
    RUN_TEST(test_walker_bites_on_a_wrong_dict_get_default);
    RUN_TEST(test_unreachable_opcode_faults);
    RUN_TEST(test_walker_unchecked_budget_over_the_typed_shapes);
    RUN_TEST(test_checker_refuses_retyping_a_local_a_defer_reads);
    RUN_TEST(test_walker_merges_parks_into_a_shared_landing_with_new_rows);
    RUN_TEST(test_retype_restore_reuses_the_class_row);
    RUN_TEST(test_written_must_on_every_path_is_clean);
    RUN_TEST(test_written_maybe_unwritten_at_a_join_is_a_finding);
    RUN_TEST(test_written_back_edge_does_not_write_the_first_iteration);
    RUN_TEST(test_written_exempts_parameters_and_captures);
    RUN_TEST(test_kind_admits_table);
    RUN_TEST(test_walker_handle_rows_are_bare_and_mis_kinds_bite);
    RUN_TEST(test_lane_counts_a_map_mismatch);
    RUN_TEST(test_lane_counts_a_width_mismatch);
    RUN_TEST(test_lane_checks_chan_for_next_flag);
    RUN_TEST(test_lane_is_silent_on_a_clean_run);
    return UNITY_END();
}
