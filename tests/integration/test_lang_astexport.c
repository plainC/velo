/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_astexport.c
 * @brief The astvalue BRIDGE (gitea #350 S5, docs/export-structured-design.md
 *        §4): a `velo_ast_node_t` -> the C MIRROR an `--emit-lib` library
 *        spells for the curated `ast` values -> a `velo_ast_node_t` again,
 *        through the library's GENERATED SHAPE TABLES and the generic
 *        converter (velo/lang/exportvalue.c) — no per-kind C anywhere but
 *        astvalue.c.
 *
 * The build runs `velo --emit-lib` on `emit_lib/astpass.velo` (the S4 fixture,
 * a velo pass over the curated set) and compiles the unit INTO THIS BINARY,
 * so `astpass.h`'s `astpass_shape_ast_<Type>` / `astpass_sum_ast_<X>` tables
 * are the artifact under test: every offset and size in them is `offsetof` /
 * `sizeof` on the mirror, written by the emitter from the same declaration
 * walk as the mirror itself.
 *
 * WHAT IS PINNED, and why each pin can fail:
 *  - For ONE NODE OF EVERY CURATED KIND (all 23 Expr variants, all 15 Stmt
 *    variants, Type / Param / KwArg / Meta / SourcePos through a decorated
 *    task, Field / StructDecl through a struct), reflect -> VM value ->
 *    mirror, and an INDEPENDENT comparator here walks the shape table and the
 *    VM value in lockstep: kinds, enum ordinals, str bytes (+ the NUL), list
 *    lengths and elements, sum tags against variant names, None-ness. Then
 *    mirror -> VM value again, deep-compared to the first. A swapped field in
 *    the table, a wrong kind, a mis-numbered tag, a dropped element: each is a
 *    named assertion here.
 *  - The `velo_astexport_*` wrappers (astvalue.h) round-trip an Expr, a Stmt
 *    and a TaskDecl back to a node equal to the original — the exact call
 *    sequence the compiler will make for a velo-written pass (#351).
 *  - `Opaque.handle` passes through as the int it is and reifies to the
 *    original's CLONE through the same ctx (DEC-X-15).
 *  - A malformed mirror (a tag outside the enum, a negative string length, a
 *    NULL list with a length, a shape naming no declaration) is a named
 *    refusal, never a crash or a silent None.
 *  - THE CORPUS LEG: every TaskDecl of every `examples/` and `apps-velo/`
 *    program goes through ast_roundtrip.c's bridge leg (reflect -> mirror ->
 *    VM -> reify equals reflect -> reify), and every task the direct leg
 *    round-trips must bridge too — the "both a VM-side and a native-side check
 *    that the values agree" pin #350 asks for, over real programs.
 *
 * The whole binary runs under the ASan tier (`asan_runtime_tier`), which is
 * what turns "the mirror aliases nothing of the VM value" into a pin: the VM
 * pools are freed before the mirror is read.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <dirent.h> /* the corpus leg lists examples/ */
#endif

#include "velo/lang/ast.h"
#include "velo/lang/ast_roundtrip.h"
#include "velo/lang/astvalue.h"
#include "velo/lang/cgexport.h"
#include "velo/lang/exportvalue.h"
#include "velo/lang/lexer.h"
#include "velo/lang/list.h"
#include "velo/lang/loader.h"
#include "velo/lang/parser.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/scheduler.h"

/* The GENERATED header (tests/integration/CMakeLists.txt): the shape tables
 * under test live here. */
#include "astpass.h"
#include "unity.h"

void
setUp(void)
{
    velo_scheduler_reset_ids(); /* the loader spins an engine per file read */
}

void
tearDown(void)
{
}

/* ---- the harness: the curated decls, through the real loader -------------
 *
 * The same shape test_lang_astvalue.c uses: a program whose only job is to
 * `from ast import *`, loaded through velo_lang_load_file so the merged
 * program carries the curated struct decls. Written to the cwd under a name
 * no other binary uses (test_velo_load.h's own uniqueness rule).
 */
static const char *const k_harness_src =
    "\"\"\"harness: import ast so its struct decls exist in the merged "
    "program.\"\"\"\n"
    "from ast import *\n"
    "\n"
    "task main() -> int:\n"
    "    \"\"\"unused; the harness exists only to merge ast's decls in.\"\"\"\n"
    "    return 0\n";

static void
load_decls(velo_lang_loaded_t *loaded, velo_astvalue_decls_t *decls)
{
    const char *path = "velo_case_astexport_harness.velo";
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    size_t len = strlen(k_harness_src);
    TEST_ASSERT_EQUAL_size_t(len, fwrite(k_harness_src, 1, len, fp));
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e = velo_lang_load_file(path, loaded, &diag);
    (void)remove(path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    TEST_ASSERT_TRUE(velo_astvalue_decls_collect(loaded->merged, decls));
}

/* ---- fragments (test_lang_astvalue.c's three parsers) -------------------- */

static velo_ast_node_t *
parse_expr_fragment(const char *src, velo_token_list_t *toks,
                    velo_ast_node_t **prog_out)
{
    char buf[1024];
    int n = snprintf(buf, sizeof buf,
                     "\"\"\"m\"\"\"\n"
                     "task main() -> int:\n"
                     "    \"\"\"m\"\"\"\n"
                     "    mut x = %s\n"
                     "    return 0\n",
                     src);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof buf);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                  velo_lexer_run(buf, strlen(buf), toks), src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                  velo_parse(toks, prog_out, NULL), src);
    velo_ast_node_t *task = (*prog_out)->items.items[0];
    velo_ast_node_t *let_stmt = task->b->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_LET, let_stmt->kind);
    TEST_ASSERT_NOT_NULL(let_stmt->b);
    return let_stmt->b;
}

static velo_ast_node_t *
parse_stmt_fragment(const char *body_src, velo_token_list_t *toks,
                    velo_ast_node_t **prog_out)
{
    char buf[2048];
    int n = snprintf(buf, sizeof buf,
                     "\"\"\"m\"\"\"\n"
                     "task main() -> int:\n"
                     "    \"\"\"m\"\"\"\n%s"
                     "import time\n", /* after: items[0] stays the task */
                     body_src);
    TEST_ASSERT_TRUE(n > 0 && n < (int)sizeof buf);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lexer_run(buf, strlen(buf), toks), body_src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                  velo_parse(toks, prog_out, NULL), body_src);
    velo_ast_node_t *task = (*prog_out)->items.items[0];
    TEST_ASSERT_EQUAL_INT(VELO_AST_BLOCK, task->b->kind);
    return task->b;
}

static velo_ast_node_t *
parse_program_src(const char *src, velo_token_list_t *toks)
{
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(src, strlen(src), toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(toks, &prog, NULL));
    return prog;
}

/* Structural node equality (test_lang_astvalue.c's assert_ast_eq): kind,
 * text, op/flag/aux and children; position only when `check_pos` (an Opaque
 * clone preserves it, a curated reify stamps the anchor's). */
static void
assert_ast_eq(const velo_ast_node_t *want, const velo_ast_node_t *got,
              bool check_pos)
{
    TEST_ASSERT_NOT_NULL(want);
    TEST_ASSERT_NOT_NULL(got);
    TEST_ASSERT_EQUAL_INT(want->kind, got->kind);
    TEST_ASSERT_EQUAL_UINT32(want->text_len, got->text_len);
    if (want->text_len > 0) {
        TEST_ASSERT_EQUAL_MEMORY(want->text, got->text, want->text_len);
    }
    TEST_ASSERT_EQUAL_INT(want->op, got->op);
    TEST_ASSERT_EQUAL_INT(want->flag, got->flag);
    TEST_ASSERT_EQUAL_INT(want->aux, got->aux);
    if (check_pos) {
        TEST_ASSERT_EQUAL_UINT32(want->line, got->line);
        TEST_ASSERT_EQUAL_UINT32(want->col, got->col);
        TEST_ASSERT_EQUAL_UINT16(want->mod_id, got->mod_id);
    }
    if (want->a != NULL || got->a != NULL) {
        assert_ast_eq(want->a, got->a, check_pos);
    }
    if (want->b != NULL || got->b != NULL) {
        assert_ast_eq(want->b, got->b, check_pos);
    }
    if (want->c != NULL || got->c != NULL) {
        assert_ast_eq(want->c, got->c, check_pos);
    }
    TEST_ASSERT_EQUAL_size_t(want->items.count, got->items.count);
    for (size_t i = 0; i < want->items.count; i++) {
        assert_ast_eq(want->items.items[i], got->items.items[i], check_pos);
    }
}

/* ---- THE INDEPENDENT COMPARATOR: shape table vs VM value -----------------
 *
 * Written here, from the table's own documented meaning (cgexport.h), not
 * shared with exportvalue.c: it is the second reader §4 speaks of. Every
 * assertion names the field (`ast.Binary.lhs`) through Unity's message.
 */

/* Unity's double assertions are compiled out in this build (no
 * UNITY_INCLUDE_DOUBLE); every value crossing here is copied bit for bit, so
 * exact equality is the right test anyway. */
static void
assert_double_eq(double want, double got)
{
    TEST_ASSERT_TRUE(want == got); /* exact: the bytes were copied, never
                                    * computed, so no tolerance applies */
}

static int64_t
read_int(const void *p, uint32_t size)
{
    int64_t v = 0;
    switch (size) {
    case 1: {
        uint8_t w; /* a C bool element */
        memcpy(&w, p, 1);
        v = w;
        break;
    }
    case 4: {
        int32_t w;
        memcpy(&w, p, 4);
        v = w;
        break;
    }
    case 8:
        memcpy(&v, p, 8);
        break;
    default:
        TEST_FAIL_MESSAGE("an integer field of a width this test cannot read");
    }
    return v;
}

static const char *
bare_name(const char *velo_name)
{
    const char *dot = strrchr(velo_name, '.');
    return dot != NULL ? dot + 1 : velo_name;
}

static void assert_mirror_matches(const velo_export_shape_t *shape,
                                  const void *mirror, velo_lang_cell_t v,
                                  const char *where);

static void
assert_sum_matches(const velo_export_sum_t *sum, const void *mirror,
                   velo_lang_cell_t v, const char *where)
{
    int64_t tag =
        read_int((const char *)mirror + sum->tag_offset, sum->tag_size);
    const void *payload;
    memcpy((void *)&payload, (const char *)mirror + sum->as_offset,
           sizeof payload);
    if (v.tag == VELO_LANG_NONE) {
        TEST_ASSERT_EQUAL_INT64_MESSAGE(0, tag, where);
        TEST_ASSERT_NULL_MESSAGE(payload, where);
        return;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_STRUCT, v.tag, where);
    TEST_ASSERT_TRUE_MESSAGE(tag >= 1 && (uint64_t)tag <= sum->nvariants,
                             where);
    TEST_ASSERT_NOT_NULL_MESSAGE(payload, where);
    const velo_export_shape_t *variant = sum->variants[tag - 1];
    /* THE TAG PIN: variant `tag` must be the struct the VM value is tagged
     * with — a tag off by one names the neighbouring variant here. */
    const char *vname = bare_name(variant->velo_name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        strlen(vname), velo_lang_struct_decl(v.as.strct)->text_len, where);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(
        vname, velo_lang_struct_decl(v.as.strct)->text, strlen(vname), where);
    assert_mirror_matches(variant, payload, v, where);
}

static void
assert_slot_matches(uint8_t kind, uint32_t size, const velo_export_shape_t *sub,
                    const velo_export_sum_t *sum, const void *src,
                    velo_lang_cell_t v, const char *where)
{
    switch ((velo_export_kind_t)kind) {
    case VELO_EXPORT_KIND_INT:
    case VELO_EXPORT_KIND_ENUM:
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_INT, v.tag, where);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(v.as.i, read_int(src, size), where);
        break;
    case VELO_EXPORT_KIND_BOOL:
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_BOOL, v.tag, where);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(v.as.b ? 1 : 0, read_int(src, size),
                                        where);
        break;
    case VELO_EXPORT_KIND_FLOAT: {
        double d;
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_FLOAT, v.tag, where);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(sizeof d, size, where);
        memcpy(&d, src, sizeof d);
        assert_double_eq(v.as.f, d);
        break;
    }
    case VELO_EXPORT_KIND_STR: {
        const velo_export_str_t *s = (const velo_export_str_t *)src;
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(sizeof *s, size, where);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_STRING, v.tag, where);
        TEST_ASSERT_EQUAL_INT64_MESSAGE((int64_t)velo_lang_str_len(v.as.str),
                                        s->len, where);
        if (s->len > 0) {
            TEST_ASSERT_EQUAL_MEMORY_MESSAGE(velo_lang_str_bytes(v.as.str),
                                             s->bytes, (size_t)s->len, where);
        }
        TEST_ASSERT_EQUAL_CHAR_MESSAGE('\0', s->bytes[s->len], where);
        break;
    }
    case VELO_EXPORT_KIND_STRUCT: {
        const void *p;
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(sizeof p, size, where);
        TEST_ASSERT_NOT_NULL_MESSAGE(sub, where);
        memcpy((void *)&p, src, sizeof p);
        if (v.tag == VELO_LANG_NONE) {
            TEST_ASSERT_NULL_MESSAGE(p, where);
        } else {
            TEST_ASSERT_NOT_NULL_MESSAGE(p, where);
            assert_mirror_matches(sub, p, v, where);
        }
        break;
    }
    case VELO_EXPORT_KIND_SUM:
        TEST_ASSERT_NOT_NULL_MESSAGE(sum, where);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(sum->size, size, where);
        assert_sum_matches(sum, src, v, where);
        break;
    case VELO_EXPORT_KIND_LIST:
    default:
        TEST_FAIL_MESSAGE(where);
    }
}

static void
assert_mirror_matches(const velo_export_shape_t *shape, const void *mirror,
                      velo_lang_cell_t v, const char *where)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_STRUCT, v.tag, where);
    TEST_ASSERT_NOT_NULL_MESSAGE(mirror, where);
    /* The shape describes THIS declaration: same name, same field count. */
    const char *sname = bare_name(shape->velo_name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        strlen(sname), velo_lang_struct_decl(v.as.strct)->text_len,
        shape->velo_name);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(sname,
                                     velo_lang_struct_decl(v.as.strct)->text,
                                     strlen(sname), shape->velo_name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(velo_lang_struct_nfields(v.as.strct),
                                     shape->nfields, shape->velo_name);
    for (uint32_t i = 0; i < shape->nfields; i++) {
        const velo_export_field_t *f = &shape->fields[i];
        char path[256];
        snprintf(path, sizeof path, "%s.%s", shape->velo_name, f->name);
        const void *src = (const char *)mirror + f->offset;
        velo_lang_cell_t fv = velo_lang_struct_get_cell(v.as.strct, i);
        if (f->kind != VELO_EXPORT_KIND_LIST) {
            assert_slot_matches(f->kind, f->size, f->sub, f->sum, src, fv,
                                path);
            continue;
        }
        const velo_export_list_view_t *view =
            (const velo_export_list_view_t *)src;
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(sizeof *view, f->size, path);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_LIST, fv.tag, path);
        TEST_ASSERT_EQUAL_INT64_MESSAGE((int64_t)velo_lang_list_len(fv.as.list),
                                        view->len, path);
        if (view->len == 0) {
            TEST_ASSERT_NULL_MESSAGE(view->items, path);
            continue;
        }
        TEST_ASSERT_NOT_NULL_MESSAGE(view->items, path);
        char epath[272];
        snprintf(epath, sizeof epath, "%s[]", path);
        for (int64_t k = 0; k < view->len; k++) {
            assert_slot_matches(
                f->elem_kind, f->elem_size, f->sub, f->sum,
                (const char *)view->items + (size_t)k * f->elem_size,
                velo_lang_list_get_cell(fv.as.list, (size_t)k), epath);
        }
    }
    (void)where;
}

/* Deep VM-value equality: the value read back from a mirror against the one
 * the mirror was made from. */
static void
assert_values_equal(velo_lang_cell_t a, velo_lang_cell_t b)
{
    TEST_ASSERT_EQUAL_INT(a.tag, b.tag);
    switch (a.tag) {
    case VELO_LANG_NONE:
        break;
    case VELO_LANG_INT:
        TEST_ASSERT_EQUAL_INT64(a.as.i, b.as.i);
        break;
    case VELO_LANG_BOOL:
        TEST_ASSERT_EQUAL_INT(a.as.b, b.as.b);
        break;
    case VELO_LANG_FLOAT:
        assert_double_eq(a.as.f, b.as.f);
        break;
    case VELO_LANG_STRING:
        TEST_ASSERT_EQUAL_size_t(velo_lang_str_len(a.as.str),
                                 velo_lang_str_len(b.as.str));
        if (velo_lang_str_len(a.as.str) > 0) {
            TEST_ASSERT_EQUAL_MEMORY(velo_lang_str_bytes(a.as.str),
                                     velo_lang_str_bytes(b.as.str),
                                     velo_lang_str_len(a.as.str));
        }
        break;
    case VELO_LANG_LIST:
        TEST_ASSERT_EQUAL_size_t(velo_lang_list_len(a.as.list),
                                 velo_lang_list_len(b.as.list));
        for (size_t i = 0; i < velo_lang_list_len(a.as.list); i++) {
            assert_values_equal(velo_lang_list_get_cell(a.as.list, i),
                                velo_lang_list_get_cell(b.as.list, i));
        }
        break;
    case VELO_LANG_STRUCT:
        /* The SAME declaration node: a value minted from a mirror must be
         * tagged with the decl reify dispatches on, not a look-alike. */
        TEST_ASSERT_EQUAL_PTR(velo_lang_struct_decl(a.as.strct),
                              velo_lang_struct_decl(b.as.strct));
        TEST_ASSERT_EQUAL_size_t(velo_lang_struct_nfields(a.as.strct),
                                 velo_lang_struct_nfields(b.as.strct));
        for (size_t i = 0; i < velo_lang_struct_nfields(a.as.strct); i++) {
            assert_values_equal(velo_lang_struct_get_cell(a.as.strct, i),
                                velo_lang_struct_get_cell(b.as.strct, i));
        }
        break;
    default:
        TEST_FAIL_MESSAGE("a value kind no curated ast value holds");
    }
}

/* Marks every curated kind a VM value's struct nodes are tagged with. */
static void
mark_kinds(velo_lang_cell_t v, const velo_astvalue_decls_t *decls,
           bool seen[VELO_ASTVAL_COUNT])
{
    if (v.tag == VELO_LANG_LIST) {
        for (size_t i = 0; i < velo_lang_list_len(v.as.list); i++) {
            mark_kinds(velo_lang_list_get_cell(v.as.list, i), decls, seen);
        }
        return;
    }
    if (v.tag != VELO_LANG_STRUCT) {
        return;
    }
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        if (decls->decl[k] == velo_lang_struct_decl(v.as.strct)) {
            seen[k] = true;
        }
    }
    for (size_t i = 0; i < velo_lang_struct_nfields(v.as.strct); i++) {
        mark_kinds(velo_lang_struct_get_cell(v.as.strct, i), decls, seen);
    }
}

/* ---- the tests ----------------------------------------------------------- */

/* The tables SAY what the mirrors ARE: a few rows read against the header's
 * own spellings (every offset is pinned by the unit's offsetof already; what
 * is checked here is that the KINDS and the cross-references name the right
 * tables). */
void
test_shape_tables_describe_the_mirrors(void)
{
    const velo_export_shape_t *bin = &astpass_shape_ast_Binary;
    TEST_ASSERT_EQUAL_STRING("ast.Binary", bin->velo_name);
    TEST_ASSERT_EQUAL_UINT32(sizeof(struct astpass_ast_Binary), bin->size);
    TEST_ASSERT_EQUAL_UINT32(4, bin->nfields);
    TEST_ASSERT_EQUAL_STRING("op", bin->fields[0].name);
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_ENUM, bin->fields[0].kind);
    TEST_ASSERT_EQUAL_UINT32(offsetof(struct astpass_ast_Binary, op),
                             bin->fields[0].offset);
    TEST_ASSERT_EQUAL_STRING("lhs", bin->fields[1].name);
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_SUM, bin->fields[1].kind);
    TEST_ASSERT_EQUAL_PTR(&astpass_sum_ast_Expr, bin->fields[1].sum);
    TEST_ASSERT_EQUAL_UINT32(offsetof(struct astpass_ast_Binary, rhs),
                             bin->fields[2].offset);
    TEST_ASSERT_EQUAL_STRING("pos", bin->fields[3].name);
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_LIST, bin->fields[3].kind);
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_STRUCT, bin->fields[3].elem_kind);
    TEST_ASSERT_EQUAL_UINT32(sizeof(struct astpass_ast_SourcePos *),
                             bin->fields[3].elem_size);
    TEST_ASSERT_EQUAL_PTR(&astpass_shape_ast_SourcePos, bin->fields[3].sub);

    /* The sums: 1-based variant order, the same the tag enum spells. */
    const velo_export_sum_t *ex = &astpass_sum_ast_Expr;
    TEST_ASSERT_EQUAL_STRING("ast.Expr", ex->velo_name);
    TEST_ASSERT_EQUAL_UINT32(23, ex->nvariants);
    TEST_ASSERT_EQUAL_PTR(&astpass_shape_ast_Ident,
                          ex->variants[astpass_ast_Expr_Ident - 1]);
    TEST_ASSERT_EQUAL_PTR(&astpass_shape_ast_Opaque,
                          ex->variants[astpass_ast_Expr_Opaque - 1]);
    TEST_ASSERT_EQUAL_UINT32(offsetof(struct astpass_ast_Expr, tag),
                             ex->tag_offset);
    TEST_ASSERT_EQUAL_UINT32(offsetof(struct astpass_ast_Expr, as),
                             ex->as_offset);
    TEST_ASSERT_EQUAL_UINT32(17, astpass_sum_ast_Stmt.nvariants);
    TEST_ASSERT_EQUAL_PTR(
        &astpass_shape_ast_Opaque,
        astpass_sum_ast_Stmt.variants[astpass_ast_Stmt_Opaque - 1]);

    /* A bool FIELD is int64_t storage with the BOOL kind (S2's finding); a
     * str field; a struct-pointer field; a main-module type carries no
     * module qualifier and a local sum is referenced by its own table. */
    const velo_export_shape_t *td = &astpass_shape_ast_TaskDecl;
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_STR, td->fields[0].kind);
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_BOOL, td->fields[2].kind);
    TEST_ASSERT_EQUAL_UINT32(sizeof(int64_t), td->fields[2].size);
    TEST_ASSERT_EQUAL_INT(VELO_EXPORT_KIND_STRUCT, td->fields[3].kind);
    TEST_ASSERT_EQUAL_PTR(&astpass_shape_ast_Type, td->fields[3].sub);
    TEST_ASSERT_EQUAL_STRING("Cell", astpass_shape_Cell.velo_name);
    TEST_ASSERT_EQUAL_PTR(&astpass_sum_Link, astpass_shape_Cell.fields[1].sum);
    TEST_ASSERT_EQUAL_UINT32(1, astpass_shape_ast_NoneLit.nfields);
    TEST_ASSERT_EQUAL_UINT32(2, astpass_shape_ast_StructDecl.nfields);
}

/* A decorated task (Meta, Param, Type, SourcePos) and a struct (StructDecl,
 * Field). */
static const char k_task_src[] = "\"\"\"m\"\"\"\n"
                                 "@bare\n"
                                 "@fancy[1, flag=True]\n"
                                 "task foo(a: int, mut b: List[str]) -> int:\n"
                                 "    \"\"\"m\"\"\"\n"
                                 "    return a\n";
static const char k_struct_src[] = "\"\"\"m\"\"\"\n"
                                   "struct S:\n"
                                   "    x: int\n"
                                   "    y: str\n";

/* A table's rows are in DECLARATION order and so are the mirror's members,
 * and C lays a struct's members out at strictly increasing addresses — so
 * every table's offsets must strictly increase, each row must end before the
 * next begins, and the last must end inside the struct. This is the ONE pin
 * that sees a PERMUTATION of offsets (teeth, plant 2: `lhs`'s row carrying
 * `rhs`'s offset and vice versa): the round trips cannot — the same table
 * drives both directions, so a consistent swap writes into the wrong slot and
 * reads it back from the same wrong slot — and a per-field spot check sees
 * only the fields it names. Over EVERY shape the two sums reach plus the
 * non-variant structs, so a new curated struct is covered by construction. */
/* The shapes already visited by the walk below: a shape pointer set (the
 * tables are a cyclic graph — Binary -> Expr -> Binary). */
typedef struct shape_set {
    const velo_export_shape_t *seen[128];
    size_t n;
} shape_set_t;

static bool
shape_set_add(shape_set_t *set, const velo_export_shape_t *shape)
{
    for (size_t i = 0; i < set->n; i++) {
        if (set->seen[i] == shape) {
            return false;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(set->n < sizeof set->seen / sizeof set->seen[0],
                             "more shapes than the walk's set holds");
    set->seen[set->n++] = shape;
    return true;
}

static void assert_shape_is_laid_out_in_order(const velo_export_shape_t *shape,
                                              shape_set_t *set);

static void
assert_sum_is_laid_out_in_order(const velo_export_sum_t *sum, shape_set_t *set)
{
    TEST_ASSERT_TRUE_MESSAGE(sum->tag_offset + sum->tag_size <= sum->as_offset,
                             sum->velo_name);
    TEST_ASSERT_TRUE_MESSAGE(sum->as_offset + sizeof(void *) <= sum->size,
                             sum->velo_name);
    for (uint32_t k = 0; k < sum->nvariants; k++) {
        assert_shape_is_laid_out_in_order(sum->variants[k], set);
    }
}

/* Every field's offset strictly follows the previous field's end, the last
 * ends inside the struct — and every shape or sum a field points at is
 * walked too, so a new curated struct is covered the moment anything
 * reaches it (review finding, N4: a hard-coded list was not "by
 * construction"). An enum row carries its table; a list row its element's. */
static void
assert_shape_is_laid_out_in_order(const velo_export_shape_t *shape,
                                  shape_set_t *set)
{
    if (!shape_set_add(set, shape)) {
        return;
    }
    uint32_t end = 0;
    for (uint32_t i = 0; i < shape->nfields; i++) {
        const velo_export_field_t *f = &shape->fields[i];
        char msg[128];
        snprintf(msg, sizeof msg,
                 "%s.%s: offset %u does not follow the "
                 "previous field's end %u",
                 shape->velo_name, f->name, f->offset, end);
        TEST_ASSERT_TRUE_MESSAGE(f->offset >= end, msg);
        TEST_ASSERT_TRUE_MESSAGE(f->size > 0, msg);
        end = f->offset + f->size;
        uint8_t k = f->kind == VELO_EXPORT_KIND_LIST ? f->elem_kind : f->kind;
        TEST_ASSERT_EQUAL_MESSAGE(k == VELO_EXPORT_KIND_STRUCT, f->sub != NULL,
                                  msg);
        TEST_ASSERT_EQUAL_MESSAGE(k == VELO_EXPORT_KIND_SUM, f->sum != NULL,
                                  msg);
        TEST_ASSERT_EQUAL_MESSAGE(k == VELO_EXPORT_KIND_ENUM, f->enm != NULL,
                                  msg);
        if (f->sub != NULL) {
            assert_shape_is_laid_out_in_order(f->sub, set);
        }
        if (f->sum != NULL) {
            assert_sum_is_laid_out_in_order(f->sum, set);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(end <= shape->size, shape->velo_name);
    TEST_ASSERT_TRUE_MESSAGE(
        shape->align > 0 && shape->size % shape->align == 0, shape->velo_name);
}

void
test_shape_tables_are_laid_out_in_declaration_order(void)
{
    shape_set_t set = {.n = 0};
    /* The ROOTS: everything an export signature names — the walk reaches
     * the rest through the fields. */
    assert_shape_is_laid_out_in_order(&astpass_shape_ast_TaskDecl, &set);
    assert_shape_is_laid_out_in_order(&astpass_shape_ast_StructDecl, &set);
    assert_shape_is_laid_out_in_order(&astpass_shape_Scalars, &set);
    assert_shape_is_laid_out_in_order(&astpass_shape_Cell, &set);
    assert_sum_is_laid_out_in_order(&astpass_sum_ast_Expr, &set);
    assert_sum_is_laid_out_in_order(&astpass_sum_ast_Stmt, &set);
    /* Every STRUCT table the header declares was reached (52: the 49
     * curated structs astpass's closure holds, plus Scalars, Cell and Stop) —
     * a shape nothing points at would be a type no export names, which the
     * closure never emits. A new curated struct raises this number. */
    TEST_ASSERT_EQUAL_size_t(52, set.n);
}

/* THE LIBRARY READS WHAT THE BRIDGE WROTE. The generated exports read a
 * mirror by field NAME at the compiler's offsets, so they are the one reader
 * the table cannot influence: a bridged `1 - 2` must render as `(1 - 2)`,
 * never `(2 - 1)`, and a bridged task's first statement and return type must
 * be what the source said. The semantic twin of the layout pin above, over
 * the shapes the fixture's printer spells. */
void
test_the_library_reads_a_bridged_mirror(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    velo_export_err_t err;
    static const struct {
        const char *src;
        const char *rendered;
        int64_t binaries;
    } rows[] = {
        {"1 - 2", "(1 - 2)", 1},
        {"a - f(b, 2 * c)", "(a - f(b, (2 * c)))", 2},
        {"-(x + 1)", "(-(x + 1))", 1},
        {"g(k=y / 2)", "g(k=(y / 2))", 1},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_ast_node_t *orig = parse_expr_fragment(rows[i].src, &toks, &prog);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        struct astpass_ast_Expr m;
        TEST_ASSERT_TRUE(velo_astexport_reflect_expr(
            &ctx, &decls, orig, arena, &astpass_sum_ast_Expr, &m));
        velo_export_str_t text = astpass_render(arena, m, &err);
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(rows[i].rendered, text.bytes,
                                         rows[i].src);
        TEST_ASSERT_EQUAL_INT64(rows[i].binaries,
                                astpass_count_binary(arena, m, &err));
        /* And the other way: the library's own result (every Int negated)
         * read back through the bridge reifies to a tree whose render agrees
         * with the library's. */
        struct astpass_ast_Expr neg = astpass_negate(arena, m, &err);
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
        velo_ast_node_t *back = velo_astexport_reify_expr(
            &ctx, &decls, prog, &astpass_sum_ast_Expr, &neg, orig);
        TEST_ASSERT_NOT_NULL_MESSAGE(back, ctx.reify_err);
        struct astpass_ast_Expr again;
        TEST_ASSERT_TRUE(velo_astexport_reflect_expr(
            &ctx, &decls, back, arena, &astpass_sum_ast_Expr, &again));
        TEST_ASSERT_EQUAL_STRING(astpass_render(arena, neg, &err).bytes,
                                 astpass_render(arena, again, &err).bytes);
        velo_ast_free(back);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = parse_program_src("\"\"\"m\"\"\"\n"
                                                  "task foo(a: int) -> str:\n"
                                                  "    \"\"\"m\"\"\"\n"
                                                  "    mut n: int = a\n"
                                                  "    return \"x\"\n",
                                                  &toks);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        void *m = NULL;
        TEST_ASSERT_TRUE(velo_astexport_reflect_taskdecl(
            &ctx, &decls, prog->items.items[0], arena,
            &astpass_shape_ast_TaskDecl, &m));
        TEST_ASSERT_EQUAL_STRING("str",
                                 astpass_ret_type_name(arena, m, &err).bytes);
        struct astpass_ast_Stmt first = astpass_first_stmt(arena, m, &err);
        TEST_ASSERT_EQUAL_STRING("Let n",
                                 astpass_stmt_name(arena, first, &err).bytes);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = parse_program_src(k_struct_src, &toks);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_structdecl(
            &ctx, &decls, &spool, &lpool, &strpool, prog->items.items[0], &v));
        velo_exportvalue_ctx_t ev;
        velo_exportvalue_ctx_init(&ev, decls.decl, VELO_ASTVAL_COUNT, NULL,
                                  NULL, NULL, NULL);
        void *m = NULL;
        TEST_ASSERT_TRUE_MESSAGE(
            velo_exportvalue_to_mirror(&ev, &astpass_shape_ast_StructDecl, v,
                                       arena, &m),
            ev.err);
        TEST_ASSERT_EQUAL_INT64(2, astpass_struct_field_count(arena, m, &err));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
        velo_exportvalue_ctx_fini(&ev);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    velo_export_arena_destroy(arena);
    astpass_fini();
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

typedef struct kind_case {
    const char *src;
    velo_astvalue_kind_t kind;
} kind_case_t;

/* One node of EVERY curated Expr variant, by source fragment. */
static const kind_case_t k_exprs[] = {
    {"x", VELO_ASTVAL_IDENT},
    {"1", VELO_ASTVAL_INT},
    {"1.5", VELO_ASTVAL_FLOAT},
    {"\"s\"", VELO_ASTVAL_STR},
    {"True", VELO_ASTVAL_BOOL},
    {"None", VELO_ASTVAL_NONELIT},
    {"'a'", VELO_ASTVAL_CHAR},
    {"b\"hi\"", VELO_ASTVAL_BYTES},
    {"50ms", VELO_ASTVAL_DURATION},
    {"1 + 2 * 3", VELO_ASTVAL_BINARY},
    {"-x", VELO_ASTVAL_UNARY},
    {"f(a, b=2)", VELO_ASTVAL_CALL}, /* also KwArg */
    {"a.b", VELO_ASTVAL_ATTR},
    {"a[1]", VELO_ASTVAL_INDEX},
    {"t[i, j]", VELO_ASTVAL_MULTIINDEX},
    {"f()!", VELO_ASTVAL_PROPAGATE},
    {"[1, 2]", VELO_ASTVAL_LISTLIT},
    {"(1, 2)", VELO_ASTVAL_TUPLELIT},
    {"{1, 2}", VELO_ASTVAL_SETLIT},
    {"{1: 2}", VELO_ASTVAL_DICTLIT},
    {"1 if c else 2", VELO_ASTVAL_COND},
    {"a[1:2]", VELO_ASTVAL_SLICE},
    {"[x for x in xs]", VELO_ASTVAL_OPAQUE},
};

/* One node of EVERY curated Stmt variant, as the first statement of a body
 * (a Block is the body itself: `NULL` marks "reflect the block node"). */
static const kind_case_t k_stmts[] = {
    {"    mut n: int = 0\n", VELO_ASTVAL_LET},
    {"    n = 1\n", VELO_ASTVAL_ASSIGN},
    {"    f()\n", VELO_ASTVAL_EXPRSTMT},
    {"    return 1\n", VELO_ASTVAL_RETURN},
    {"    fail E(\"boom\")\n", VELO_ASTVAL_FAIL},
    {"    if c:\n        pass\n    elif d:\n        pass\n    else:\n"
     "        pass\n",
     VELO_ASTVAL_IF},
    {"    while c:\n        pass\n", VELO_ASTVAL_WHILE},
    {"    for i in xs:\n        pass\n", VELO_ASTVAL_FOR},
    {NULL, VELO_ASTVAL_BLOCK},
    {"    pass\n", VELO_ASTVAL_PASS},
    {"    break\n", VELO_ASTVAL_BREAK},
    {"    continue\n", VELO_ASTVAL_CONTINUE},
    {"    time.sleep(50ms)\n", VELO_ASTVAL_SLEEP},
    {"    defer:\n        pass\n", VELO_ASTVAL_DEFER},
    {"    with Domain(100) as d:\n        pass\n", VELO_ASTVAL_WITH},
    {"    match x:\n        case S(a, _) if a > 0:\n            pass\n"
     "        case 1 | 2:\n            pass\n        case y:\n"
     "            pass\n",
     VELO_ASTVAL_MATCH},
    /* A sequence pattern is not curated (ast.PatKind): the whole match
     * stays Opaque. */
    {"    match xs:\n        case [a, b]:\n            pass\n",
     VELO_ASTVAL_OPAQUE},
};

/* reflect -> mirror (field-by-field against the VM value) -> VM value (deep
 * equal), for a sum value through @p sum or a struct value through @p shape. */
static void
cross_and_compare(const velo_astvalue_decls_t *decls, velo_lang_cell_t v,
                  const velo_export_sum_t *sum,
                  const velo_export_shape_t *shape,
                  bool seen[VELO_ASTVAL_COUNT])
{
    mark_kinds(v, decls, seen);
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    velo_lang_struct_pool_t spool2 = {0};
    velo_lang_list_pool_t lpool2 = {0};
    velo_lang_string_pool_t strpool2 = {0};
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(&ev, decls->decl, VELO_ASTVAL_COUNT,
                              &decls->layouts, &spool2, &lpool2, &strpool2);
    velo_lang_cell_t back;
    if (sum != NULL) {
        char *m = calloc(1, sum->size);
        TEST_ASSERT_NOT_NULL(m);
        TEST_ASSERT_TRUE_MESSAGE(
            velo_exportvalue_to_mirror_sum(&ev, sum, v, arena, m), ev.err);
        assert_sum_matches(sum, m, v, sum->velo_name);
        TEST_ASSERT_TRUE_MESSAGE(
            velo_exportvalue_from_mirror_sum(&ev, sum, m, &back), ev.err);
        free(m);
    } else {
        void *m = NULL;
        TEST_ASSERT_TRUE_MESSAGE(
            velo_exportvalue_to_mirror(&ev, shape, v, arena, &m), ev.err);
        assert_mirror_matches(shape, m, v, shape->velo_name);
        TEST_ASSERT_TRUE_MESSAGE(
            velo_exportvalue_from_mirror(&ev, shape, m, &back), ev.err);
    }
    assert_values_equal(v, back);
    velo_exportvalue_ctx_fini(&ev);
    velo_lang_struct_pool_free(&spool2);
    velo_lang_list_pool_free(&lpool2);
    velo_lang_string_pool_free(&strpool2);
    velo_export_arena_destroy(arena);
}

void
test_every_curated_kind_crosses_into_its_mirror_and_back(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    bool seen[VELO_ASTVAL_COUNT] = {false};

    for (size_t c = 0; c < sizeof k_exprs / sizeof k_exprs[0]; c++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_ast_node_t *orig =
            parse_expr_fragment(k_exprs[c].src, &toks, &prog);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE_MESSAGE(velo_astvalue_reflect_expr(&ctx, &decls,
                                                            &spool, &lpool,
                                                            &strpool, orig, &v),
                                 k_exprs[c].src);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(decls.decl[k_exprs[c].kind],
                                      velo_lang_struct_decl(v.as.strct),
                                      k_exprs[c].src);
        cross_and_compare(&decls, v, &astpass_sum_ast_Expr, NULL, seen);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    for (size_t c = 0; c < sizeof k_stmts / sizeof k_stmts[0]; c++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        const char *src = k_stmts[c].src != NULL ? k_stmts[c].src
                                                 : "    pass\n    return 0\n";
        velo_ast_node_t *body = parse_stmt_fragment(src, &toks, &prog);
        velo_ast_node_t *orig =
            k_stmts[c].src != NULL ? body->items.items[0] : body;
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE_MESSAGE(velo_astvalue_reflect_stmt(&ctx, &decls,
                                                            &spool, &lpool,
                                                            &strpool, orig, &v),
                                 src);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(decls.decl[k_stmts[c].kind],
                                      velo_lang_struct_decl(v.as.strct), src);
        cross_and_compare(&decls, v, &astpass_sum_ast_Stmt, NULL, seen);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = parse_program_src(k_task_src, &toks);
        velo_ast_node_t *task = prog->items.items[0];
        TEST_ASSERT_EQUAL_INT(VELO_AST_TASK_DECL, task->kind);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_taskdecl(
            &ctx, &decls, &spool, &lpool, &strpool, task, &v));
        cross_and_compare(&decls, v, NULL, &astpass_shape_ast_TaskDecl, seen);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = parse_program_src(k_struct_src, &toks);
        velo_ast_node_t *sd = prog->items.items[0];
        TEST_ASSERT_EQUAL_INT(VELO_AST_STRUCT_DECL, sd->kind);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        velo_lang_struct_pool_t spool = {0};
        velo_lang_list_pool_t lpool = {0};
        velo_lang_string_pool_t strpool = {0};
        velo_lang_cell_t v;
        TEST_ASSERT_TRUE(velo_astvalue_reflect_structdecl(
            &ctx, &decls, &spool, &lpool, &strpool, sd, &v));
        cross_and_compare(&decls, v, NULL, &astpass_shape_ast_StructDecl, seen);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    /* EVERY curated kind crossed — the roster is the pin, so a kind added to
     * astvalue.h without a fragment here fails by name. MacroError is not an
     * ast node kind (a fallible macro's failure channel) and is never
     * reflected. */
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        if (k == VELO_ASTVAL_MACRO_ERROR) {
            continue;
        }
        char msg[96];
        snprintf(msg, sizeof msg, "curated kind %zu (%.*s) never crossed", k,
                 (int)decls.decl[k]->text_len, decls.decl[k]->text);
        TEST_ASSERT_TRUE_MESSAGE(seen[k], msg);
    }
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* An Opaque crosses as its handle (DEC-X-15) and comes back as the original's
 * CLONE — position included — through the same ctx that reflected it. */
void
test_opaque_handle_passes_through_and_reifies_to_the_clone(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_ast_node_t *orig =
        parse_expr_fragment("[x for x in xs]", &toks, &prog);

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    velo_export_arena_t *arena = velo_export_arena_create();
    struct astpass_ast_Expr m;
    TEST_ASSERT_TRUE(velo_astexport_reflect_expr(&ctx, &decls, orig, arena,
                                                 &astpass_sum_ast_Expr, &m));
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Opaque, m.tag);
    TEST_ASSERT_NOT_NULL(m.as.Opaque);
    TEST_ASSERT_EQUAL_size_t(1, ctx.opaque_count);
    TEST_ASSERT_EQUAL_INT64(0, m.as.Opaque->handle); /* the first handle */
    TEST_ASSERT_EQUAL_PTR(orig, ctx.opaque_nodes[m.as.Opaque->handle]);
    TEST_ASSERT_EQUAL_INT64(1, m.as.Opaque->pos.len);
    TEST_ASSERT_EQUAL_UINT32(orig->line,
                             (uint32_t)m.as.Opaque->pos.items[0]->line);

    velo_ast_node_t *back = velo_astexport_reify_expr(
        &ctx, &decls, prog, &astpass_sum_ast_Expr, &m, orig);
    TEST_ASSERT_NOT_NULL_MESSAGE(back, ctx.reify_err);
    assert_ast_eq(orig, back, true);
    velo_ast_free(back);

    /* A handle the ctx never issued is a refusal, not a read past the
     * registry. */
    struct astpass_ast_Opaque bogus = {.handle = 42, .pos = {NULL, 0}};
    struct astpass_ast_Expr bm = {.tag = astpass_ast_Expr_Opaque,
                                  .as = {.Opaque = &bogus}};
    TEST_ASSERT_NULL(velo_astexport_reify_expr(
        &ctx, &decls, prog, &astpass_sum_ast_Expr, &bm, orig));

    velo_export_arena_destroy(arena);
    velo_astvalue_ctx_fini(&ctx);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* The wrappers the compiler will call (#351): reflect into the library's
 * mirror, reify back, equal to the original — an Expr, a Stmt, a TaskDecl. */
void
test_bridge_wrappers_round_trip_expr_stmt_and_taskdecl(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    velo_export_arena_t *arena = velo_export_arena_create();

    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_ast_node_t *orig = parse_expr_fragment(
            "f(1 + x, \"s\", g(a)[2], k=-3.5)", &toks, &prog);
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        struct astpass_ast_Expr m;
        TEST_ASSERT_TRUE(velo_astexport_reflect_expr(
            &ctx, &decls, orig, arena, &astpass_sum_ast_Expr, &m));
        TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Call, m.tag);
        TEST_ASSERT_EQUAL_INT64(3, m.as.Call->args.len);
        TEST_ASSERT_EQUAL_INT64(1, m.as.Call->kwargs.len);
        TEST_ASSERT_EQUAL_STRING("k", m.as.Call->kwargs.items[0]->name.bytes);
        /* The mirror is a COPY: the VM scratch the wrapper used is gone, and
         * every string lives in the arena, NUL-terminated. */
        TEST_ASSERT_EQUAL_STRING("\"s\"",
                                 m.as.Call->args.items[1].as.Str->text.bytes);
        velo_ast_node_t *back = velo_astexport_reify_expr(
            &ctx, &decls, prog, &astpass_sum_ast_Expr, &m, orig);
        TEST_ASSERT_NOT_NULL_MESSAGE(back, ctx.reify_err);
        assert_ast_eq(orig, back, false);
        velo_ast_free(back);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        velo_ast_node_t *body = parse_stmt_fragment("    for i in xs:\n"
                                                    "        if i > 1:\n"
                                                    "            n = n + i\n"
                                                    "        else:\n"
                                                    "            continue\n"
                                                    "    return n\n",
                                                    &toks, &prog);
        velo_ast_node_t *orig = body->items.items[0];
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        struct astpass_ast_Stmt m;
        TEST_ASSERT_TRUE(velo_astexport_reflect_stmt(
            &ctx, &decls, orig, arena, &astpass_sum_ast_Stmt, &m));
        TEST_ASSERT_EQUAL_INT(astpass_ast_Stmt_For, m.tag);
        TEST_ASSERT_EQUAL_INT64(1, m.as.For->body.len);
        TEST_ASSERT_EQUAL_INT(astpass_ast_Stmt_If, m.as.For->body.items[0].tag);
        velo_ast_node_t *back = velo_astexport_reify_stmt(
            &ctx, &decls, prog, &astpass_sum_ast_Stmt, &m, orig);
        TEST_ASSERT_NOT_NULL_MESSAGE(back, ctx.reify_err);
        assert_ast_eq(orig, back, false);
        velo_ast_free(back);
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = parse_program_src(k_task_src, &toks);
        velo_ast_node_t *task = prog->items.items[0];
        velo_astvalue_ctx_t ctx;
        velo_astvalue_ctx_init(&ctx);
        void *m = NULL;
        TEST_ASSERT_TRUE(velo_astexport_reflect_taskdecl(
            &ctx, &decls, task, arena, &astpass_shape_ast_TaskDecl, &m));
        const struct astpass_ast_TaskDecl *td = m;
        TEST_ASSERT_EQUAL_STRING("foo", td->name.bytes);
        TEST_ASSERT_EQUAL_INT64(2, td->params.len);
        TEST_ASSERT_EQUAL_INT64(1, td->params.items[1]->mutable);
        TEST_ASSERT_EQUAL_STRING("List",
                                 td->params.items[1]->type_ann->name.bytes);
        TEST_ASSERT_EQUAL_INT64(1, td->has_ret);
        TEST_ASSERT_EQUAL_STRING("int", td->ret_type->name.bytes);
        TEST_ASSERT_EQUAL_INT64(2, td->metas.len);
        TEST_ASSERT_EQUAL_STRING("fancy", td->metas.items[1]->name.bytes);
        velo_ast_node_t *back = velo_astexport_reify_taskdecl(
            &ctx, &decls, prog, &astpass_shape_ast_TaskDecl, m, task);
        TEST_ASSERT_NOT_NULL_MESSAGE(back, ctx.reify_err);
        assert_ast_eq(task, back, false);
        velo_ast_free(back);
        /* A None TaskDecl mirror names no declaration: NULL, and says so. */
        TEST_ASSERT_NULL(velo_astexport_reify_taskdecl(
            &ctx, &decls, prog, &astpass_shape_ast_TaskDecl, NULL, task));
        TEST_ASSERT_NOT_NULL(strstr(ctx.reify_err, "None"));
        velo_astvalue_ctx_fini(&ctx);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    velo_export_arena_destroy(arena);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* A mirror a host (or a pass) got wrong is a NAMED refusal. */
void
test_a_malformed_mirror_is_refused_by_name(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(&ev, decls.decl, VELO_ASTVAL_COUNT,
                              &decls.layouts, &spool, &lpool, &strpool);
    velo_lang_cell_t v;

    /* A tag outside the enum, with a payload. */
    struct astpass_ast_Ident id = {.name = velo_export_str_from_cstr("x"),
                                   .pos = {NULL, 0}};
    struct astpass_ast_Expr e = {.tag = astpass_ast_Expr_Ident,
                                 .as = {.Ident = &id}};
    /* A tag outside the enum, written through the table's own tag slot (an
     * enum-typed cast of 99 is itself out of range for the analyzer). */
    const int64_t bad = 99;
    TEST_ASSERT_EQUAL_UINT32(sizeof(int), astpass_sum_ast_Expr.tag_size);
    const int bad_tag = (int)bad;
    memcpy((char *)&e + astpass_sum_ast_Expr.tag_offset, &bad_tag,
           sizeof bad_tag);
    TEST_ASSERT_FALSE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &e, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "tag 99"), ev.err);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, v.tag);

    /* Tag 0, and a known tag over a NULL payload: None, never an error. */
    e.tag = astpass_ast_Expr_NONE;
    TEST_ASSERT_TRUE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &e, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, v.tag);
    e.tag = astpass_ast_Expr_Ident;
    e.as.Ident = NULL;
    TEST_ASSERT_TRUE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &e, &v));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, v.tag);

    /* A negative string length, named by its field path. */
    id.name.len = -1;
    e.as.Ident = &id;
    TEST_ASSERT_FALSE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &e, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "ast.Ident.name"), ev.err);
    id.name.len = 1;

    /* A list with NULL items and a length, inside a Call. */
    struct astpass_ast_Call call = {
        .callee = e, .args = {NULL, 3}, .kwargs = {NULL, 0}, .pos = {NULL, 0}};
    struct astpass_ast_Expr ce = {.tag = astpass_ast_Expr_Call,
                                  .as = {.Call = &call}};
    TEST_ASSERT_FALSE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &ce, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "ast.Call.args"), ev.err);

    /* A well-formed Call reads back whole, and the sum payload came through
     * the Ident shape: the same ctx, after refusals, is still usable. */
    call.args.len = 0;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &ce, &v),
        ev.err);
    TEST_ASSERT_EQUAL_PTR(decls.decl[VELO_ASTVAL_CALL],
                          velo_lang_struct_decl(v.as.strct));
    TEST_ASSERT_EQUAL_PTR(
        decls.decl[VELO_ASTVAL_IDENT],
        velo_lang_struct_decl(
            velo_lang_struct_get_cell(v.as.strct, 0).as.strct));

    /* An unknown tag over a NULL payload is a refusal too (S2): the tag is
     * checked before the payload is read as None. */
    e.tag = (enum astpass_ast_Expr_tag)0;
    memcpy((char *)&e + astpass_sum_ast_Expr.tag_offset, &bad_tag,
           sizeof bad_tag);
    e.as.Ident = NULL;
    TEST_ASSERT_FALSE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &e, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "tag 99"), ev.err);
    e.tag = astpass_ast_Expr_Ident;
    e.as.Ident = &id;

    /* An enum ordinal the declaration does not have, in a FIELD (S1): the
     * generated in-converter faults on it; so does this reader, by path. */
    struct astpass_ast_Binary bin = {
        .op = astpass_ast_BinOp_ADD, .lhs = e, .rhs = e, .pos = {NULL, 0}};
    /* The ordinal is written through the table's own slot: an enum-typed
     * cast of 99 is itself out of range for the analyzer. */
    const int bad_op = 99;
    TEST_ASSERT_EQUAL_UINT32(sizeof bad_op,
                             astpass_shape_ast_Binary.fields[0].size);
    memcpy((char *)&bin + astpass_shape_ast_Binary.fields[0].offset, &bad_op,
           sizeof bad_op);
    struct astpass_ast_Expr be = {.tag = astpass_ast_Expr_Binary,
                                  .as = {.Binary = &bin}};
    TEST_ASSERT_FALSE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &be, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(ev.err, "ast.Binary.op: enum ordinal 99 is not a member of "
                       "'ast.BinOp'"),
        ev.err);
    bin.op = astpass_ast_BinOp_ADD;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_from_mirror_sum(&ev, &astpass_sum_ast_Expr, &be, &v),
        ev.err);

    /* A shape with FEWER fields than its declaration (B1): the case of a
     * library compiled before a field was added to `ast.velo` — refused when
     * the shape is resolved, never a VM struct with too few slots for
     * astvalue's positional reads. And one whose rows are misnamed. */
    const velo_export_shape_t short_binary = {
        "ast.Binary", sizeof(struct astpass_ast_Binary),
        _Alignof(struct astpass_ast_Binary), 1,
        astpass_shape_ast_Binary.fields};
    TEST_ASSERT_FALSE(
        velo_exportvalue_from_mirror(&ev, &short_binary, &bin, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(ev.err, "ast.Binary: the shape has 1 fields, the declaration 4"),
        ev.err);
    velo_export_field_t rotated[4];
    memcpy(rotated, astpass_shape_ast_Binary.fields, sizeof rotated);
    rotated[0] = astpass_shape_ast_Binary.fields[1];
    rotated[1] = astpass_shape_ast_Binary.fields[0];
    const velo_export_shape_t misnamed = {
        "ast.Binary", sizeof(struct astpass_ast_Binary),
        _Alignof(struct astpass_ast_Binary), 4, rotated};
    TEST_ASSERT_FALSE(velo_exportvalue_from_mirror(&ev, &misnamed, &bin, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(ev.err, "field 0 is 'lhs' in the shape but 'op' in the "
                       "declaration"),
        ev.err);

    /* A shape naming no candidate declaration. */
    static const velo_export_shape_t nope = {"Nope", 8, 8, 0, NULL};
    char eight[8] = {0};
    TEST_ASSERT_FALSE(velo_exportvalue_from_mirror(&ev, &nope, eight, &v));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "no struct declaration"),
                                 ev.err);

    /* The other direction: a VM value tagged with a declaration that is not a
     * variant of the sum (a TaskDecl where an Expr was declared). */
    velo_export_arena_t *arena = velo_export_arena_create();
    struct velo_lang_struct *td =
        velo_lang_struct_new(&spool, decls.layout[VELO_ASTVAL_TASKDECL]);
    TEST_ASSERT_NOT_NULL(td);
    struct astpass_ast_Expr out;
    TEST_ASSERT_FALSE(velo_exportvalue_to_mirror_sum(
        &ev, &astpass_sum_ast_Expr,
        velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(td)),
        arena, &out));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "not a variant"), ev.err);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, out.tag);
    velo_export_arena_destroy(arena);

    velo_exportvalue_ctx_fini(&ev);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* Sharing and cycles cross the bridge intact in both directions: a VM graph
 * with one node under two fields becomes one mirror node under two pointers,
 * and back; a mirror ring becomes a VM ring. */
void
test_sharing_and_cycles_cross_the_bridge(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t loaded;
    load_decls(&loaded, &decls);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    /* The library's local types as candidates: Cell / Stop live in
     * astpass.velo, not in `ast`, so a program declaring them is loaded. */
    const char *path = "velo_case_astexport_cells.velo";
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fputs("\"\"\"cells\"\"\"\n"
          "struct Cell:\n    v: int\n    link: Link\n"
          "struct Stop:\n    why: str\n"
          "type Link = Cell | Stop\n"
          "task main() -> int:\n    \"\"\"m\"\"\"\n    return 0\n",
          fp);
    fclose(fp);
    velo_lang_loaded_t cells;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e = velo_lang_load_file(path, &cells, &diag);
    (void)remove(path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    /* Recorded types first: the loader does not check, and a layout reads
     * each FIELD's recorded type (gitea #753; this test interned untyped
     * ANY-cell layouts until then). */
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(cells.merged, &diag, &types),
        diag.msg);
    /* The program's TYPED layouts, as the compiler would intern them (the
     * loaded program's recorded types are alive): the bridge stamps a
     * FROM-mirror struct from this table (gitea #560 S2). */
    velo_lang_struct_layouts_t lay = {0};
    const velo_ast_node_t *cell_decl = NULL;
    for (size_t i = 0; i < cells.merged->items.count; i++) {
        const velo_ast_node_t *d = cells.merged->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL) {
            TEST_ASSERT_NOT_NULL(
                velo_lang_struct_layouts_intern(&lay, d, NULL, 0));
        }
        if (d->kind == VELO_AST_STRUCT_DECL && d->text_len == 4 &&
            memcmp(d->text, "Cell", 4) == 0) {
            cell_decl = d;
        }
    }
    TEST_ASSERT_NOT_NULL(cell_decl);
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(
        &ev, (const velo_ast_node_t *const *)cells.merged->items.items,
        cells.merged->items.count, &lay, &spool, &lpool, &strpool);

    /* A ring of two VM cells. */
    struct velo_lang_struct *a = velo_lang_struct_new(
        &spool, velo_lang_struct_layouts_find(&lay, cell_decl));
    struct velo_lang_struct *b = velo_lang_struct_new(
        &spool, velo_lang_struct_layouts_find(&lay, cell_decl));
    velo_lang_struct_set_cell(
        a, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(1)));
    velo_lang_struct_set_cell(
        a, 1, velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(b)));
    velo_lang_struct_set_cell(
        b, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(2)));
    velo_lang_struct_set_cell(
        b, 1, velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(a)));
    velo_export_arena_t *arena = velo_export_arena_create();
    void *m = NULL;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_to_mirror(
            &ev, &astpass_shape_Cell,
            velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(a)),
            arena, &m),
        ev.err);
    const struct astpass_Cell *ma = m;
    TEST_ASSERT_EQUAL_INT64(1, ma->v);
    TEST_ASSERT_EQUAL_INT(astpass_Link_Cell, ma->link.tag);
    TEST_ASSERT_EQUAL_INT64(2, ma->link.as.Cell->v);
    TEST_ASSERT_EQUAL_PTR(ma, ma->link.as.Cell->link.as.Cell); /* the ring */
    /* The library itself walks the bridged ring: 7 steps over 1,2,1,2,1,2,1. */
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_err_t err;
    TEST_ASSERT_EQUAL_INT64(10, astpass_walk(arena, ma, 7, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* And back: one VM node per mirror node, the ring closed. */
    velo_lang_cell_t back;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_from_mirror(&ev, &astpass_shape_Cell, m, &back),
        ev.err);
    struct velo_lang_struct *ra = back.as.strct;
    struct velo_lang_struct *rb = velo_lang_struct_get_cell(ra, 1).as.strct;
    TEST_ASSERT_EQUAL_PTR(cell_decl, velo_lang_struct_decl(rb));
    TEST_ASSERT_EQUAL_INT64(2, velo_lang_struct_get_cell(rb, 0).as.i);
    TEST_ASSERT_EQUAL_PTR(ra, velo_lang_struct_get_cell(rb, 1).as.strct);
    /* A library-built ring (3 cells, the last linking the first) reads back
     * as a VM ring too. */
    struct astpass_Cell *ring = astpass_ring_cells(arena, 3, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_from_mirror(&ev, &astpass_shape_Cell, ring, &back),
        ev.err);
    struct velo_lang_struct *r1 = back.as.strct;
    struct velo_lang_struct *r3 =
        velo_lang_struct_get_cell(velo_lang_struct_get_cell(r1, 1).as.strct, 1)
            .as.strct;
    TEST_ASSERT_EQUAL_INT64(3, velo_lang_struct_get_cell(r3, 0).as.i);
    TEST_ASSERT_EQUAL_PTR(r1, velo_lang_struct_get_cell(r3, 1).as.strct);
    /* A Stop ends a chain: the other variant, with its str. */
    struct astpass_Cell *stopped =
        astpass_stopped(arena, velo_export_str_from_cstr("done"), &err);
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_from_mirror(&ev, &astpass_shape_Cell, stopped, &back),
        ev.err);
    TEST_ASSERT_EQUAL_INT64(7,
                            velo_lang_struct_get_cell(back.as.strct, 0).as.i);
    velo_lang_cell_t stop = velo_lang_struct_get_cell(back.as.strct, 1);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, stop.tag);
    TEST_ASSERT_EQUAL_size_t(
        4,
        velo_lang_str_len(velo_lang_struct_get_cell(stop.as.strct, 0).as.str));
    TEST_ASSERT_EQUAL_MEMORY(
        "done",
        velo_lang_str_bytes(velo_lang_struct_get_cell(stop.as.strct, 0).as.str),
        4);
    astpass_fini();

    velo_export_arena_destroy(arena);
    velo_exportvalue_ctx_fini(&ev);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_lang_struct_layouts_free(&lay);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&cells);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&loaded);
}

/* Every scalar list element kind, a float field and an enum element (review
 * finding, S5): no `ast` type reaches these converter arms, so a hand-built
 * VM value of astpass's own `Scalars` crosses out — read through the mirror's
 * TYPED members (a `bool *` element is one byte, a `double` eight, an enum
 * its C width) and by the LIBRARY (`scalar_total`) — and back, deep-equal.
 * The candidates are a program declaring the same struct, which is how the
 * compiler side always works: a shape meets a declaration by name. */
void
test_scalar_lists_and_floats_cross_the_bridge(void)
{
    const char *path = "velo_case_astexport_scalars.velo";
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fputs("\"\"\"scalars\"\"\"\n"
          "from ast import BinOp\n"
          "struct Scalars:\n    f: float\n    xs: List[int]\n"
          "    bs: List[bool]\n    es: List[BinOp]\n    ss: List[str]\n"
          "    ys: List[bytes]\n    fs: List[float]\n"
          "task main() -> int:\n    \"\"\"m\"\"\"\n    return 0\n",
          fp);
    fclose(fp);
    velo_lang_loaded_t prog;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e = velo_lang_load_file(path, &prog, &diag);
    (void)remove(path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    /* Recorded types first (gitea #753): a layout reads each FIELD's. */
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog.merged, &diag, &types),
        diag.msg);
    const velo_ast_node_t *sdecl = NULL;
    for (size_t i = 0; i < prog.merged->items.count; i++) {
        const velo_ast_node_t *d = prog.merged->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && d->text_len == 7 &&
            memcmp(d->text, "Scalars", 7) == 0) {
            sdecl = d;
        }
    }
    TEST_ASSERT_NOT_NULL(sdecl);
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    /* The program's TYPED layouts (gitea #560 S2), as the compiler interns
     * them; `Scalars`' own is what `v` below is stamped with. */
    velo_lang_struct_layouts_t lay = {0};
    for (size_t i = 0; i < prog.merged->items.count; i++) {
        const velo_ast_node_t *d = prog.merged->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL) {
            TEST_ASSERT_NOT_NULL(
                velo_lang_struct_layouts_intern(&lay, d, NULL, 0));
        }
    }
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(
        &ev, (const velo_ast_node_t *const *)prog.merged->items.items,
        prog.merged->items.count, &lay, &spool, &lpool, &strpool);

    struct velo_lang_struct *v = velo_lang_struct_new(
        &spool, velo_lang_struct_layouts_find(&lay, sdecl));
    TEST_ASSERT_NOT_NULL(v);
    velo_lang_struct_set_cell(
        v, 0, velo_lang_cell_make(VELO_LANG_FLOAT, velo_lang_float(0.5)));
    /* xs is stamped ANY (a cell column): the refusal check at the end stores
     * a deliberately WRONG bool element into it, which an INT stamp's Debug
     * admissibility check (gitea #412 S3a) would abort on. */
    struct velo_lang_list *xs = velo_lang_list_new(&lpool, 3, VELO_LT_ANY);
    velo_lang_list_set_cell(
        xs, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(1)));
    velo_lang_list_set_cell(
        xs, 1, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(-2)));
    velo_lang_list_set_cell(
        xs, 2, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(INT64_MAX)));
    velo_lang_struct_set_cell(
        v, 1, velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(xs)));
    struct velo_lang_list *bs = velo_lang_list_new(&lpool, 3, VELO_LT_BOOL);
    velo_lang_list_set_cell(
        bs, 0, velo_lang_cell_make(VELO_LANG_BOOL, velo_lang_bool(true)));
    velo_lang_list_set_cell(
        bs, 1, velo_lang_cell_make(VELO_LANG_BOOL, velo_lang_bool(false)));
    velo_lang_list_set_cell(
        bs, 2, velo_lang_cell_make(VELO_LANG_BOOL, velo_lang_bool(true)));
    velo_lang_struct_set_cell(
        v, 2, velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(bs)));
    struct velo_lang_list *es = velo_lang_list_new(&lpool, 2, VELO_LT_ENUM);
    velo_lang_list_set_cell(
        es, 0,
        velo_lang_cell_make(VELO_LANG_INT,
                            velo_lang_int(astpass_ast_BinOp_SUB)));
    velo_lang_list_set_cell(
        es, 1,
        velo_lang_cell_make(VELO_LANG_INT,
                            velo_lang_int(astpass_ast_BinOp_MUL)));
    velo_lang_struct_set_cell(
        v, 3, velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(es)));
    struct velo_lang_list *ss = velo_lang_list_new(&lpool, 2, VELO_LT_STRING);
    velo_lang_list_set_cell(
        ss, 0,
        velo_lang_cell_make(
            VELO_LANG_STRING,
            velo_lang_string_value(velo_lang_string_new(&strpool, "ab", 2))));
    velo_lang_list_set_cell(
        ss, 1,
        velo_lang_cell_make(
            VELO_LANG_STRING,
            velo_lang_string_value(velo_lang_string_new(&strpool, "", 0))));
    velo_lang_struct_set_cell(
        v, 4, velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(ss)));
    struct velo_lang_list *ys = velo_lang_list_new(&lpool, 1, VELO_LT_BYTES);
    velo_lang_list_set_cell(
        ys, 0,
        velo_lang_cell_make(
            VELO_LANG_STRING,
            velo_lang_string_value(velo_lang_string_new(&strpool, "x\0y", 3))));
    velo_lang_struct_set_cell(
        v, 5, velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(ys)));
    struct velo_lang_list *fs = velo_lang_list_new(&lpool, 2, VELO_LT_FLOAT);
    velo_lang_list_set_cell(
        fs, 0, velo_lang_cell_make(VELO_LANG_FLOAT, velo_lang_float(1.25)));
    velo_lang_list_set_cell(
        fs, 1, velo_lang_cell_make(VELO_LANG_FLOAT, velo_lang_float(-0.75)));
    velo_lang_struct_set_cell(
        v, 6, velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(fs)));
    velo_lang_cell_t val =
        velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(v));

    velo_export_arena_t *arena = velo_export_arena_create();
    void *m = NULL;
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_to_mirror(&ev, &astpass_shape_Scalars, val, arena, &m),
        ev.err);
    const struct astpass_Scalars *sc = m;
    assert_double_eq(0.5, sc->f);
    TEST_ASSERT_EQUAL_INT64(3, sc->xs.len);
    TEST_ASSERT_EQUAL_INT64(-2, sc->xs.items[1]);
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, sc->xs.items[2]);
    TEST_ASSERT_EQUAL_INT64(3, sc->bs.len);
    TEST_ASSERT_EQUAL_UINT32(sizeof(bool),
                             astpass_shape_Scalars.fields[2].elem_size);
    TEST_ASSERT_TRUE(sc->bs.items[0]);
    TEST_ASSERT_FALSE(sc->bs.items[1]);
    TEST_ASSERT_TRUE(sc->bs.items[2]);
    TEST_ASSERT_EQUAL_INT(astpass_ast_BinOp_SUB, sc->es.items[0]);
    TEST_ASSERT_EQUAL_INT(astpass_ast_BinOp_MUL, sc->es.items[1]);
    TEST_ASSERT_EQUAL_STRING("ab", sc->ss.items[0].bytes);
    TEST_ASSERT_EQUAL_INT64(0, sc->ss.items[1].len);
    TEST_ASSERT_EQUAL_STRING("", sc->ss.items[1].bytes);
    TEST_ASSERT_EQUAL_INT64(3, sc->ys.items[0].len);
    TEST_ASSERT_EQUAL_MEMORY("x\0y", sc->ys.items[0].bytes, 4);
    assert_double_eq(-0.75, sc->fs.items[1]);
    /* The LIBRARY reads the bridged mirror: 0.5 + (1 - 2 + INT64_MAX) ... is
     * not representable, so total a second, small value instead. */
    velo_lang_list_set_cell(
        xs, 2, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(4)));
    TEST_ASSERT_TRUE_MESSAGE(
        velo_exportvalue_to_mirror(&ev, &astpass_shape_Scalars, val, arena, &m),
        ev.err);
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_err_t err;
    /* 0.5 + (1 - 2 + 4) + 2 true + (1 + 2) + (2 + 0) + 3 + (1.25 - 0.75) */
    assert_double_eq(14.0, astpass_scalar_total(arena, m, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct astpass_Scalars *echoed = astpass_scalar_echo(arena, m, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* And back from the library's own result, deep-equal to the value. */
    velo_lang_cell_t back;
    TEST_ASSERT_TRUE_MESSAGE(velo_exportvalue_from_mirror(
                                 &ev, &astpass_shape_Scalars, echoed, &back),
                             ev.err);
    assert_values_equal(val, back);
    /* An enum ELEMENT the declaration does not have is refused on the way
     * in (the in-converter's `enum_ok` rule, S1), and so is a bool list
     * element where an int list was declared on the way out (N2). */
    const int bad_elem = 77; /* written as bytes: see the Binary.op row */
    TEST_ASSERT_EQUAL_UINT32(sizeof bad_elem,
                             astpass_shape_Scalars.fields[3].elem_size);
    memcpy(echoed->es.items, &bad_elem, sizeof bad_elem);
    TEST_ASSERT_FALSE(velo_exportvalue_from_mirror(&ev, &astpass_shape_Scalars,
                                                   echoed, &back));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(ev.err, "Scalars.es[]: enum ordinal 77"), ev.err);
    velo_lang_list_set_cell(
        xs, 0, velo_lang_cell_make(VELO_LANG_BOOL, velo_lang_bool(true)));
    TEST_ASSERT_FALSE(velo_exportvalue_to_mirror(&ev, &astpass_shape_Scalars,
                                                 val, arena, &m));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ev.err, "Scalars.xs[]: a non-int"),
                                 ev.err);
    astpass_fini();
    velo_export_arena_destroy(arena);
    velo_exportvalue_ctx_fini(&ev);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_lang_struct_layouts_free(&lay);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&prog);
}

#if !defined(_WIN32)
/* THE CORPUS LEG: every TaskDecl of every program under examples/ and
 * apps-velo/ (the same corpus tools/ast_census.sh sweeps, minus the stdlib
 * modules that cannot stand alone) goes through ast_roundtrip.c's bridge
 * leg. Every task the direct round trip handles must bridge, with no
 * mismatch and no error — so `bridge_ok == ok` is the assertion, not a
 * floor that a silently skipped leg could satisfy. */
static void
sweep_dir(const char *dir, const velo_astvalue_decls_t *decls,
          const velo_ast_roundtrip_bridge_t *bridge,
          velo_ast_roundtrip_report_t *report, size_t *swept, size_t *skipped)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", VELO_REPO_ROOT, dir);
    DIR *d = opendir(path);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, path);
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        size_t n = strlen(ent->d_name);
        if (n < 6 || strcmp(ent->d_name + n - 5, ".velo") != 0) {
            continue;
        }
        char file[1280];
        snprintf(file, sizeof file, "%s/%s", path, ent->d_name);
        velo_scheduler_reset_ids();
        velo_lang_loaded_t loaded;
        velo_lang_eval_diag_t diag = {0};
        if (velo_lang_load_file(file, &loaded, &diag) != VELO_SUCCESS) {
            (*skipped)++;
            continue;
        }
        velo_lang_typeinfo_t *types = NULL;
        if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
            VELO_SUCCESS) {
            velo_lang_typeinfo_free(types);
            velo_lang_loaded_free(&loaded);
            (*skipped)++;
            continue;
        }
        size_t before_mismatch = report->bridge_mismatch;
        size_t before_error = report->bridge_error;
        velo_ast_roundtrip_check_program(loaded.merged, decls, stderr, NULL,
                                         bridge, VELO_AST_ROUNDTRIP_CENSUS_C,
                                         report);
        if (report->bridge_mismatch != before_mismatch ||
            report->bridge_error != before_error) {
            fprintf(stderr, "astexport: bridge leg failed in %s\n", file);
        }
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        (*swept)++;
    }
    closedir(d);
}
#endif

/* The bridge leg does not disturb the census (review finding, S3): a
 * program with Opaque nodes tallies the same total with and without the
 * bridge — the bridged reflect walks the same task a second time, and the
 * hook is silenced around it. */
void
test_bridge_leg_leaves_the_opaque_census_alone(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t harness;
    load_decls(&harness, &decls);
    const char *path = "velo_case_astexport_census.velo";
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fputs("\"\"\"census\"\"\"\n"
          "task pick(x: int) -> int:\n    \"\"\"m\"\"\"\n"
          "    match [x]:\n        case [1]:\n            return 10\n"
          "    mut ys: List[int] = [y * 2 for y in [1, 2]]\n"
          "    return len(ys)\n"
          "task main() -> int:\n    \"\"\"m\"\"\"\n    return pick(1)\n",
          fp);
    fclose(fp);
    velo_lang_loaded_t prog;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e = velo_lang_load_file(path, &prog, &diag);
    (void)remove(path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    size_t totals[2] = {0, 0};
    for (int pass = 0; pass < 2; pass++) {
        velo_ast_roundtrip_bridge_t bridge = {&astpass_shape_ast_TaskDecl};
        velo_ast_roundtrip_report_t report = {0};
        TEST_ASSERT_TRUE(velo_ast_roundtrip_check_program(
            prog.merged, &decls, stderr, NULL, pass == 1 ? &bridge : NULL,
            VELO_AST_ROUNDTRIP_CENSUS_C, &report));
        for (size_t i = 0; i < report.census_count; i++) {
            totals[pass] += report.census[i].count;
        }
        /* Every task whose primary leg compared ok is bridged: pick, main
         * and any prelude method (ListIter.next) the merged program holds. */
        TEST_ASSERT_TRUE(report.ok >= 2);
        TEST_ASSERT_EQUAL_size_t(0, report.mismatch + report.error);
        TEST_ASSERT_EQUAL_size_t(pass == 1 ? report.ok : 0, report.bridge_ok);
        TEST_ASSERT_EQUAL_size_t(0,
                                 report.bridge_mismatch + report.bridge_error);
        velo_ast_roundtrip_report_destroy(&report);
    }
    TEST_ASSERT_TRUE(totals[0] >= 2); /* the sequence-pattern match and the
                                       * comprehension */
    TEST_ASSERT_EQUAL_size_t(totals[0], totals[1]);
    velo_lang_loaded_free(&prog);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&harness);
}

/* Round-trip @p src (loaded, not checked, so its generics are still there)
 * into @p report. */
static void
round_trip_source(const velo_astvalue_decls_t *decls, const char *src,
                  velo_ast_roundtrip_report_t *report)
{
    const char *path = "velo_case_astexport_generic.velo";
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fputs(src, fp);
    fclose(fp);
    velo_lang_loaded_t prog;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e = velo_lang_load_file(path, &prog, &diag);
    (void)remove(path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    TEST_ASSERT_TRUE(
        velo_ast_roundtrip_check_program(prog.merged, decls, stderr, NULL, NULL,
                                         VELO_AST_ROUNDTRIP_CENSUS_C, report));
    velo_lang_loaded_free(&prog);
}

/* gitea #1329: a generic task round-trips through `TaskDecl.type_params`; a
 * value parameter's annotation is not carried, so that task declines. Each
 * count is against the same program without the two generics (the merged
 * prelude has its own). */
void
test_generic_task_round_trips(void)
{
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t harness;
    load_decls(&harness, &decls);
    velo_ast_roundtrip_report_t plain = {0};
    round_trip_source(&decls,
                      "\"\"\"generic\"\"\"\n"
                      "task main() -> int:\n    \"\"\"m\"\"\"\n"
                      "    return 0\n",
                      &plain);
    velo_ast_roundtrip_report_t gen = {0};
    round_trip_source(
        &decls,
        "\"\"\"generic\"\"\"\n"
        "task first[T, U](xs: List[T], u: U) -> T:\n    \"\"\"f\"\"\"\n"
        "    return xs[0]\n"
        "task fill[N: int](v: int) -> int:\n    \"\"\"g\"\"\"\n"
        "    return v * N\n"
        "task main() -> int:\n    \"\"\"m\"\"\"\n"
        "    return 0\n",
        &gen);
    TEST_ASSERT_EQUAL_size_t(0, gen.mismatch + gen.error);
    TEST_ASSERT_EQUAL_size_t(plain.ok + 1, gen.ok); /* first[T, U] */
    TEST_ASSERT_EQUAL_size_t(plain.declined + 1, gen.declined); /* fill */
    velo_ast_roundtrip_report_destroy(&plain);
    velo_ast_roundtrip_report_destroy(&gen);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&harness);
}

void
test_corpus_bridge_leg_agrees_with_the_direct_round_trip(void)
{
#if defined(_WIN32)
    TEST_IGNORE_MESSAGE("the corpus listing uses dirent.h (POSIX)");
#else
    velo_astvalue_decls_t decls;
    velo_lang_loaded_t harness;
    load_decls(&harness, &decls);
    velo_ast_roundtrip_bridge_t bridge = {&astpass_shape_ast_TaskDecl};
    velo_ast_roundtrip_report_t report = {0};
    size_t swept = 0;
    size_t skipped = 0;
    sweep_dir("examples", &decls, &bridge, &report, &swept, &skipped);
    sweep_dir("apps-velo", &decls, &bridge, &report, &swept, &skipped);
    fprintf(stderr,
            "astexport: %zu programs swept (%zu skipped the front end): %zu "
            "tasks ok, %zu bridged ok, %zu bridge mismatch, %zu bridge error\n",
            swept, skipped, report.ok, report.bridge_ok, report.bridge_mismatch,
            report.bridge_error);
    TEST_ASSERT_TRUE_MESSAGE(swept >= 100, "the corpus shrank: fewer than 100 "
                                           "programs reached the sweep");
    TEST_ASSERT_TRUE(report.ok >= 300);
    TEST_ASSERT_EQUAL_size_t(0, report.bridge_mismatch);
    TEST_ASSERT_EQUAL_size_t(0, report.bridge_error);
    TEST_ASSERT_EQUAL_size_t(report.ok, report.bridge_ok);
    velo_ast_roundtrip_report_destroy(&report);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&harness);
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_shape_tables_describe_the_mirrors);
    RUN_TEST(test_shape_tables_are_laid_out_in_declaration_order);
    RUN_TEST(test_the_library_reads_a_bridged_mirror);
    RUN_TEST(test_every_curated_kind_crosses_into_its_mirror_and_back);
    RUN_TEST(test_opaque_handle_passes_through_and_reifies_to_the_clone);
    RUN_TEST(test_bridge_wrappers_round_trip_expr_stmt_and_taskdecl);
    RUN_TEST(test_a_malformed_mirror_is_refused_by_name);
    RUN_TEST(test_sharing_and_cycles_cross_the_bridge);
    RUN_TEST(test_scalar_lists_and_floats_cross_the_bridge);
    RUN_TEST(test_bridge_leg_leaves_the_opaque_census_alone);
    RUN_TEST(test_generic_task_round_trips);
    RUN_TEST(test_corpus_bridge_leg_agrees_with_the_direct_round_trip);
    return UNITY_END();
}
