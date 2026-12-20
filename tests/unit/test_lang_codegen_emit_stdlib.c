/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_emit_stdlib.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * `--emit-lib`/`--emit-module`, the `model` and `datasets` stdlib modules,
 * tensor optimisation, macro hygiene (#438) and the scoped-pool rewind
 * emission pins. The named-loop and `coop` escape cases are in
 * test_lang_codegen_emit_coop.c.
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
#include "velo/lang/mangle.h"
#include "velo/lang/parser.h"
#include "velo/lang/value.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

/* --- `--emit-lib` (EMB1): the C-backend half of the export gate
 * -------------
 *
 * The CHECKER owns what may CROSS the boundary (test_lang_typecheck.c's
 * test_export_signature_is_validated). What lives here is the pair of facts
 * only this backend knows: a library has no entry point, and an `@export`ed
 * task must lower to a plain C symbol. */

/* Run the `--emit-lib` backend over a case, returning its code and (when
 * @p want is non-NULL) asserting the diagnostic names the rule. Both
 * outputs go to temporary files: this pins the GATE, and the emitted text
 * of the positive row is inspected by the next test. */
static velo_error_code_t
emit_lib_case(const char *name, const char *want, char *cbuf, size_t ccap,
              char *hbuf, size_t hcap)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lexer_run(src, strlen(src), &toks), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, velo_parse(&toks, &prog, NULL),
                                  name);
    FILE *cf = tmpfile();
    FILE *hf = tmpfile();
    TEST_ASSERT_NOT_NULL(cf);
    TEST_ASSERT_NOT_NULL(hf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_lang_codegen_lib(prog, cf, hf, "mathkit", "mathkit.h", &diag);
    if (want != NULL) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    }
    if (cbuf != NULL) {
        TEST_ASSERT_EQUAL_INT(0, fseek(cf, 0, SEEK_SET));
        size_t n = fread(cbuf, 1, ccap - 1, cf);
        cbuf[n] = '\0';
    }
    if (hbuf != NULL) {
        TEST_ASSERT_EQUAL_INT(0, fseek(hf, 0, SEEK_SET));
        size_t n = fread(hbuf, 1, hcap - 1, hf);
        hbuf[n] = '\0';
    }
    fclose(cf);
    fclose(hf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

void
test_emit_lib_gate(void)
{
    char declined_hdr[64];
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              emit_lib_case("emit_lib_rejects_a_main",
                                            "has no entry point", NULL, 0,
                                            declined_hdr, sizeof declined_hdr));
    /* A declined unit commits no header (the capture is discarded). */
    TEST_ASSERT_EQUAL_STRING("", declined_hdr);
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              emit_lib_case("emit_lib_needs_an_export",
                                            "found no `@export` task", NULL, 0,
                                            NULL, 0));
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              emit_lib_case("emit_lib_rejects_an_async_export",
                                            "asynchronous", NULL, 0, NULL, 0));
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS, emit_lib_case("emit_lib_rejects_an_init_export",
                                    "the library's boot", NULL, 0, NULL, 0));
    /* gitea #350 S3 (review finding): two velo types whose C mirrors would
     * share one name are refused HERE, not left to the host's compiler. */
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_rejects_a_list_mirror_collision",
                      "share the name 'mathkit_List_int' (a struct and a List)",
                      NULL, 0, NULL, 0));
    /* THE POSITIVE ROW, without which a `--emit-lib` that refused
     * everything would pass all five above. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_emits_a_library", NULL, NULL, 0, NULL, 0));
}

/* The two outputs are ONE artifact, and this is the only test that reads
 * the TEXT of either. It asserts the coupling the end-to-end integration
 * test (tests/integration/test_lang_emit_lib.c) relies on and cannot itself
 * see: the unit includes the header it was given the name of, so a
 * declaration that disagreed with a definition is a compile error there.
 * Everything else about the surface — that the functions link, answer, and
 * report a fault — is that test's, because only a real compile and run can
 * say so. */
void
test_emit_lib_emits_a_header_and_a_unit(void)
{
    static char cbuf[65536];
    static char hbuf[16384];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_lib_case("emit_lib_emits_a_library", NULL, cbuf,
                                        sizeof cbuf, hbuf, sizeof hbuf));
    /* No driver contract: the three VELO_CG_MAIN_* macros describe a `main`
     * this unit does not have. */
    TEST_ASSERT_NULL(strstr(cbuf, "VELO_CG_MAIN_KIND"));
    /* The unit includes its own generated header — the coupling. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "#include \"mathkit.h\""));
    /* No unused-function suppression: the helper GC drops what the unit
     * does not call, so the unit compiles clean under -Wall without one
     * (gitea #1059; the namekit and vmulti builds prove it under the
     * ladder's compiler, this row under every compiler). */
    TEST_ASSERT_NULL(strstr(cbuf, "-Wunused-function"));
    TEST_ASSERT_NULL(strstr(cbuf, "4505"));
    /* A `T ! E` cell constructor nothing calls is dropped too. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "LibBad_0_i64"));
    TEST_ASSERT_NULL(
        strstr(cbuf, "LibBad_0_i64" VELO_MANGLE_JOINT_INTERNAL "new("));
    /* The boot pair and one wrapper, defined in the unit and declared in
     * the header. Spelled the same way in both because ONE emitter writes
     * both. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "mathkit_init(void)"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "bool mathkit_init(void);"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "void mathkit_fini(void);"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf,
                                "int64_t mathkit_add(int64_t a, int64_t b, "
                                "velo_export_err_t *velo__eout);"));
    /* The header guard is the prefix UPPER-CASED (the C convention), which
     * is not the prefix the symbols carry — two spellings of one name, so
     * both are pinned. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "#ifndef VELO_EXPORT_MATHKIT_H"));
    /* A fallible export threads the latch and reports WHERE, which is what
     * makes the fault reach a host instead of the process. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_cg_fault_site(velo_cgsite_get())"));
    /* A non-exported task gets no wrapper: `@export` is a declaration, not
     * a default. */
    TEST_ASSERT_NULL(strstr(hbuf, "mathkit_worker"));
    /* A SCALAR-ONLY library says nothing about result arenas: no export
     * takes one, and the ownership paragraph is not emitted (gitea #350 S1
     * left this header byte-identical but for the re-entrancy sentence). */
    TEST_ASSERT_NULL(strstr(hbuf, "velo_export_arena_t"));
    TEST_ASSERT_NULL(strstr(hbuf, "OWNERSHIP CONTRACT"));
}

/* gitea #350 S1 (closing #200): the str/bytes surface's TEXT. The end-to-end
 * behaviour — bytes, len, the NUL, the deep copies, the fault's zero value,
 * the re-entrancy refusal — is tests/integration/test_lang_emit_lib.c's,
 * under ASan; what only this test can see is the SHAPE of the declarations
 * the host compiles against, and that the wrapper carries the three
 * mechanisms the contract rests on. */
void
test_emit_lib_str_exports_take_the_result_arena(void)
{
    static char cbuf[65536];
    static char hbuf[16384];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_lib_case("emit_lib_emits_str_exports", NULL,
                                        cbuf, sizeof cbuf, hbuf, sizeof hbuf));
    /* A by-reference RETURN: the arena is the first parameter, the return
     * type is the mirror. */
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "velo_export_str_t mathkit_shout(velo_export_arena_t "
                     "*velo__out, velo_export_str_t s, velo_export_err_t "
                     "*velo__eout);"));
    /* A by-reference PARAMETER alone also takes the arena (one rule, not a
     * per-position one), and the scalar return keeps its spelling. */
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "int64_t mathkit_blen(velo_export_arena_t *velo__out, "
                     "velo_export_str_t b, velo_export_err_t *velo__eout);"));
    /* The scalar-only export beside them is UNCHANGED — no host moves. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf,
                                "int64_t mathkit_add(int64_t a, int64_t b, "
                                "velo_export_err_t *velo__eout);"));
    /* The header states the contract once and points at its one copy. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "THE OWNERSHIP CONTRACT"));
    /* The unit: the in-copy into the LIBRARY arena (rule 1)… */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo_cgstr_dup(velo__arena, &velo__v_s)"));
    /* …the out-copy into the CALLER's arena, on the success arm only (rules
     * 2-3), with the pre-copy mark it rewinds to on OOM… */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_export_str_copy("));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_arena_rewind(&velo__out->"));
    /* …the zero value on every refused path, never the internal NULL… */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "return velo_export_str_empty();"));
    /* …the named faults of rule 5: a NULL arena and a malformed string… */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "if (velo__out == NULL) {"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "if (s.len < 0 || (s.bytes == NULL && s.len != 0)) {"));
    /* …the body guarded on the in-copy's success (an in-copy OOM latches but
     * hands back the empty sentinel, and the body must not run on it)… */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "if (velo__status == VELO_SUCCESS) {"));
    /* …and a re-entrant fini refused (rule 5 holds for the boot pair). */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "if (velo__lib.velo__busy) {\n"
                                      "        return; /* re-entrant"));
    /* …and the re-entrancy flag (DEC-X-10), set and cleared. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "if (velo__lib.velo__busy) {"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo__lib.velo__busy = true;"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo__lib.velo__busy = false;"));
}

/* The INFALLIBLE by-reference arm (gitea #350 S1 review finding: emitted by
 * no fixture). No fault-site table, so: the latch is bound for the in-copy
 * and rebound to NULL BEFORE the body (in that order), the body runs under
 * the in-copy guard, and the fault report is position-less. */
void
test_emit_lib_infallible_str_exports_confine_the_latch(void)
{
    static char cbuf[65536];
    static char hbuf[16384];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_lib_case("emit_lib_emits_infallible_str_exports",
                                        NULL, cbuf, sizeof cbuf, hbuf,
                                        sizeof hbuf));
    TEST_ASSERT_NULL(strstr(cbuf, "velo_cg_fault_site("));
    TEST_ASSERT_NULL(strstr(cbuf, "velo_cgsite_reset();"));
    /* Order within the `ident` wrapper: bind -> in-copy -> bind NULL ->
     * guarded body. */
    const char *w = strstr(cbuf, "\nmathkit_ident(");
    TEST_ASSERT_NOT_NULL(w);
    const char *bind = strstr(w, "velo_cgerr_bind(velo__err);");
    const char *copy = strstr(w, "velo_cgstr_dup(velo__arena, &velo__v_s)");
    const char *unbind = strstr(w, "velo_cgerr_bind(NULL);");
    const char *guard = strstr(w, "if (velo__status == VELO_SUCCESS) {");
    const char *body = strstr(w, "velo_user_ident(");
    TEST_ASSERT_NOT_NULL(bind);
    TEST_ASSERT_NOT_NULL(copy);
    TEST_ASSERT_NOT_NULL(unbind);
    TEST_ASSERT_NOT_NULL(guard);
    TEST_ASSERT_NOT_NULL(body);
    TEST_ASSERT_TRUE(bind < copy && copy < unbind && unbind < guard &&
                     guard < body);
    /* The position-less report. */
    TEST_ASSERT_NOT_NULL(strstr(
        w, "velo_export_err_set(velo__eout, velo__status, NULL, 0, 0);"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "velo_export_str_t mathkit_ident(velo_export_arena_t "
                     "*velo__out, velo_export_str_t s, velo_export_err_t "
                     "*velo__eout);"));
}

/* gitea #350 S2: the struct/enum MIRROR surface's TEXT. The end-to-end
 * behaviour — the round trips, sharing, cycles, the None pointer, the fault's
 * NULL, the named refusals — is tests/integration/test_lang_emit_lib.c's,
 * under ASan; what only this test can see is the SHAPE a host compiles
 * against and the mechanisms the unit's converters rest on. */
void
test_emit_lib_struct_exports_mirror_the_declaration(void)
{
    static char cbuf[131072];
    static char hbuf[16384];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_lib_case("emit_lib_emits_struct_exports", NULL,
                                        cbuf, sizeof cbuf, hbuf, sizeof hbuf));
    /* THE MIRRORS, in the header: the enum with its values, the forward
     * declarations, then each struct — velo field names, mirror field types,
     * a struct pointer noted as None-able, a C-keyword field escaped and
     * said so, `@align` carried. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "enum mathkit_Color {\n"
                                      "    mathkit_Color_RED = 0,\n"
                                      "    mathkit_Color_GREEN = 1\n"
                                      "};"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_Point;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "/* A point. */\n"
                     "struct mathkit_Point {\n"
                     "    int64_t x;\n"
                     "    velo_export_str_t label;\n"
                     "    enum mathkit_Color color;\n"
                     "    struct mathkit_Point *next; /* NULL = None */\n"
                     "};"));
    /* A bool FIELD is int64_t in the mirror (the unit's own representation),
     * says so, and is normalised to 0/1 by the in-converter. */
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "    int64_t switch_; /* a velo bool: 0 or 1 */ /* the velo "
              "field `switch` (a reserved C name) */"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_Wide {\n"
                                      "    VELO_EXPORT_ALIGNAS(16) int64_t x;\n"
                                      "};"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "THE C MIRRORS"));
    /* THE SIGNATURES: a struct parameter is a const pointer, a struct return
     * a plain pointer (DEC-X-14), an enum by value; a struct signature takes
     * the result arena (by-reference), an enum-only one does not. */
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "struct mathkit_Point *mathkit_shift(velo_export_arena_t "
                     "*velo__out, const struct mathkit_Point *p, int64_t dx, "
                     "velo_export_err_t *velo__eout);"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "struct mathkit_Line *mathkit_twin(velo_export_arena_t "
                     "*velo__out, const struct mathkit_Point *p, "
                     "velo_export_err_t *velo__eout);"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "enum mathkit_Color mathkit_paint(enum "
                                      "mathkit_Color c, velo_export_err_t "
                                      "*velo__eout);"));
    /* The header names no internal type. */
    TEST_ASSERT_NULL(strstr(hbuf, "velo_user_"));
    TEST_ASSERT_NULL(strstr(hbuf, "velo_cgstr"));
    /* THE CONVERTERS, in the unit: by-NAME assignment across the two structs
     * (the drift guard — a header disagreeing with its unit fails to
     * compile), the map-threaded prologue (record BEFORE copying fields),
     * the enum validator, the string-field in-copy, the `@align` receipt. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "mathkit_Point___I___in(velo_arena_t "
                                      "*velo__arena, const struct "
                                      "mathkit_Point *velo__src,"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "    velo__o->x = velo__src->x;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o->switch_ = velo__src->switch_ != 0;\n"));
    /* The prologue STOPS on a latched status (an OOM in the map must not
     * turn a cyclic graph into unbounded recursion — review finding). */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {\n"
              "        return NULL;\n"));
    /* THE TYPE PINS: a scalar / enum field's mirror type and internal type
     * are each asserted through _Generic (a drift there would otherwise
     * convert silently), and every enum member's VALUE is asserted equal on
     * both sides (the converters' casts are value-preserving only then). */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "_Static_assert(_Generic(((struct mathkit_Point *)0)->x, int64_t: "
        "1, default: 0) &&\n"
        "                   _Generic(((struct velo_user_Point *)0)->x, "
        "int64_t: 1, default: 0),\n"
        "               \"Point.x: the C mirror's field type drifted from "
        "the unit's\");"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "_Generic(((struct mathkit_Point *)0)->color, enum mathkit_Color: "
        "1, default: 0) &&"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "_Static_assert((int64_t)mathkit_Color_GREEN == "
              "(int64_t)velo_user_Color___S___GREEN,\n"
              "               \"Color.GREEN: the C mirror's value drifted from "
              "the unit's\");"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o->label = mathkit___I___in_str(velo__arena, "
                     "velo__src->label, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o->color = (enum velo_user_Color)velo__src->"
                     "color;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o->next = mathkit_Point___I___in(velo__arena, "
                     "velo__src->next, velo__seen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o->color = (enum mathkit_Color)velo__src->"
                     "color;\n"));
    /* The map is the HASHED velo_cgptrmap since S3 (S2's velo_cgdict_ii was a
     * linear scan); the node is still recorded BEFORE its fields are copied. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo_cgptrmap_set(velo__arena, velo__seen, "
                     "velo__src, velo__o);\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    void *velo__hit = velo_cgptrmap_find(velo__seen, "
                     "velo__src);\n"));
    /* (The unit's INTERNAL struct copy, velo_cguser_<S>___I___copy___I___rec,
     * still threads a velo_cgdict_ii named velo__seen — only the export
     * converters moved to the hashed map, so no negative pin on the old name
     * here.) */
    TEST_ASSERT_NOT_NULL(strstr(cbuf,
                                "mathkit_Color___I___enum_ok(int64_t velo__v)"
                                "\n{\n    return velo__v == 0 || "
                                "velo__v == 1;\n}"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "_Static_assert(_Alignof(struct mathkit_Wide) == 16,"));
    /* Direction: Line is reached only as a RETURN, so it gets an
     * out-converter and NO in-converter; Point is both. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "mathkit_Line___I___out("));
    TEST_ASSERT_NULL(strstr(cbuf, "mathkit_Line___I___in("));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "mathkit_Point___I___out("));
    /* THE WRAPPER: every struct argument of a call shares ONE map; the
     * enum argument is validated before the body and cast at the call; the
     * struct out-copy binds its own latch and rewinds on OOM. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo__a_p = mathkit_Point___I___in(velo__arena, p, "
                     "&velo__iseen, velo__err);"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo_cgptrmap velo__iseen = {(const void **)0, "
                     "(void **)0, 0, 0};\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "if (!mathkit_Color___I___enum_ok((int64_t)c)) {"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "(enum velo_user_Color)c)"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "return (enum mathkit_Color)velo__r;"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_cgerr_bind(&velo__ostatus);"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "velo__o = mathkit_Point___I___out(velo__out, velo__arena, "
              "velo__r, &velo__oseen,"));
    /* THE SHAPE TABLES (gitea #350 S5): declared `extern const` in the
     * header after the mirrors, defined in the unit with every offset and
     * size an offsetof/sizeof on the mirror's own member — one row per field
     * in declaration order, the kind from the same category walk as the
     * mirror (a bool field is BOOL over int64_t storage; a struct pointer
     * names its pointee's table; a sum field its sum table). A field-less
     * struct has no array and `nfields` 0. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "THE SHAPE TABLES"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "extern const velo_export_shape_t mathkit_shape_Point;\n"
                     "extern const velo_export_shape_t mathkit_shape_Opts;\n"
                     "extern const velo_export_shape_t mathkit_shape_Wide;\n"
                     "extern const velo_export_shape_t mathkit_shape_Line;\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "static const velo_export_field_t mathkit_Point___I___fields[] = {\n"
        "    {\"x\", (uint32_t)offsetof(struct mathkit_Point, x), "
        "(uint32_t)sizeof(((struct mathkit_Point *)0)->x),\n"
        "     VELO_EXPORT_KIND_INT, 0, 0, NULL, NULL, NULL},\n"
        "    {\"label\", (uint32_t)offsetof(struct mathkit_Point, label), "
        "(uint32_t)sizeof(((struct mathkit_Point *)0)->label),\n"
        "     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},\n"
        "    {\"color\", (uint32_t)offsetof(struct mathkit_Point, color), "
        "(uint32_t)sizeof(((struct mathkit_Point *)0)->color),\n"
        "     VELO_EXPORT_KIND_ENUM, 0, 0, NULL, NULL, "
        "&mathkit_Color___I___enum},\n"
        "    {\"next\", (uint32_t)offsetof(struct mathkit_Point, next), "
        "(uint32_t)sizeof(((struct mathkit_Point *)0)->next),\n"
        "     VELO_EXPORT_KIND_STRUCT, 0, 0, &mathkit_shape_Point, NULL, "
        "NULL},\n"
        "};\n"
        "const velo_export_shape_t mathkit_shape_Point = {\"Point\", "
        "(uint32_t)sizeof(struct mathkit_Point), (uint32_t)_Alignof(struct "
        "mathkit_Point), 4, "
        "mathkit_Point___I___fields};\n"));
    /* THE ENUM TABLE (review finding, S1): the member values in declaration
     * order and the @flags bit, unit-private, pointed at by every ENUM row
     * — the reader refuses what E's `enum_ok` validator refuses. */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "static const int64_t mathkit_Color___I___enumvals[] = {0, 1};\n"
              "static const velo_export_enum_t mathkit_Color___I___enum = "
              "{\"Color\", 2, mathkit_Color___I___enumvals, false};\n"));
    /* The C-keyword field is spelled with cx_ident's escape in the offsetof
     * and with the VELO name in the row; the bool kind over int64 storage. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    {\"switch\", (uint32_t)offsetof(struct mathkit_Opts, "
                     "switch_), (uint32_t)sizeof(((struct mathkit_Opts *)0)->"
                     "switch_),\n"
                     "     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},\n"));
    const char *shape_decl = strstr(hbuf, "extern const velo_export_shape_t");
    const char *last_mirror = strstr(hbuf, "struct mathkit_Line {");
    TEST_ASSERT_NOT_NULL(shape_decl);
    TEST_ASSERT_NOT_NULL(last_mirror);
    TEST_ASSERT_TRUE(last_mirror < shape_decl);
}

/* gitea #350 S3: a `List[T]` crosses BY VALUE as `struct <stem>_List_<T>
 * {items, len}` (DEC-X-5) — one mirror per DISTINCT element kind, defined
 * after the struct forward declarations and before the struct definitions
 * (a list FIELD is by value), its converters ITERATIVE over the elements and
 * threading the call's one identity map only for a struct element. The text
 * pins the mirror spellings, the by-value signatures (parameter and return),
 * a list field, the converters' shapes and the element-type pin; the
 * behaviour (sharing, cycles, faults, the 10^5-element crossing) is
 * tests/integration/test_lang_emit_lib.c's. */
void
test_emit_lib_list_exports_mirror_the_element(void)
{
    static char cbuf[262144];
    static char hbuf[32768];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_lib_case("emit_lib_emits_list_exports", NULL,
                                        cbuf, sizeof cbuf, hbuf, sizeof hbuf));
    /* THE MIRRORS: one struct per element kind, `items` the element's mirror
     * type (a struct element a pointer, so a NULL slot is None), after the
     * forward declarations and before the struct that holds one by value. */
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "/* A velo List[int]: `len` elements at `items`; {NULL, 0} "
              "is empty. */\n"
              "struct mathkit_List_int {\n"
              "    int64_t *items;\n"
              "    int64_t len;\n"
              "};"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_List_float {\n"
                                      "    double *items;\n"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_List_bool {\n"
                                      "    bool *items;\n"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_List_str {\n"
                                      "    velo_export_str_t *items;\n"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_List_bytes {\n"
                                      "    velo_export_str_t *items;\n"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_List_Color {\n"
                                      "    enum mathkit_Color *items;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "struct mathkit_List_Point {\n"
                     "    struct mathkit_Point **items; /* an element that is "
                     "NULL is None */\n"
                     "    int64_t len;\n"
                     "};"));
    const char *fwd = strstr(hbuf, "struct mathkit_Point;\n");
    const char *lst = strstr(hbuf, "struct mathkit_List_Point {");
    const char *def = strstr(hbuf, "struct mathkit_Bag {");
    TEST_ASSERT_NOT_NULL(fwd);
    TEST_ASSERT_NOT_NULL(lst);
    TEST_ASSERT_NOT_NULL(def);
    TEST_ASSERT_TRUE(fwd < lst && lst < def);
    /* A list FIELD is the mirror by value. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_Bag {\n"
                                      "    struct mathkit_List_Point items;\n"
                                      "    struct mathkit_List_str tags;\n"
                                      "};"));
    /* THE SIGNATURES: by value in a parameter and in a return, the arena
     * first (a list is by-reference: its items live in an arena). */
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "int64_t mathkit_total(velo_export_arena_t *velo__out, "
                     "struct mathkit_List_int xs, velo_export_err_t "
                     "*velo__eout);"));
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "struct mathkit_List_Point mathkit_heads("
              "velo_export_arena_t *velo__out, struct mathkit_List_Point "
              "ps, velo_export_err_t *velo__eout);"));
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "struct mathkit_List_float mathkit_halves("
              "velo_export_arena_t *velo__out, struct mathkit_List_float "
              "xs, velo_export_err_t *velo__eout);"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "{NULL, 0} for a list"));
    TEST_ASSERT_NULL(strstr(hbuf, "velo_list_i64"));
    TEST_ASSERT_NULL(strstr(hbuf, "O(n^2)"));
    /* THE CONVERTERS: a map parameter only for a struct element; the
     * in-converter refuses the two malformed shapes and fills a blank list
     * slot by slot; the out-converter mints `items` in the caller's arena and
     * casts/puns per element; the element-type pin. */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "static velo_list_i64 *mathkit_List_int___I___in(velo_arena_t "
              "*, struct mathkit_List_int, velo_error_code_t *);"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "static velo_list_i64 *mathkit_List_Point___I___in("
                     "velo_arena_t *, struct mathkit_List_Point, velo_cgptrmap "
                     "*, velo_error_code_t *);"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "static struct mathkit_List_Point mathkit_List_Point___I___out("
              "velo_export_arena_t *, velo_arena_t *, const "
              "velo_list_i64 *, velo_cgptrmap *, velo_error_code_t *);"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "static struct mathkit_List_float mathkit_List_float___I___out("
              "velo_export_arena_t *, const velo_list_i64 *, "
              "velo_error_code_t *);"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    if (velo__src.len < 0 || (velo__src.items == NULL "
                     "&& velo__src.len != 0)) {\n"
                     "        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo_cglist_i64_blank(velo__arena, velo__src.len);"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "        velo__o->velo__items[velo__k] = "
                     "velo_cg_f64_to_slot(velo__src.items[velo__k]);\n"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "        velo__o->velo__items[velo__k] = "
                                      "velo__src.items[velo__k] ? 1 : 0;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "        velo__o->velo__items[velo__k] = "
                     "(int64_t)(uintptr_t)mathkit_Point___I___in(\n"
                     "            velo__arena, velo__src.items[velo__k], "
                     "velo__seen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "        if (!mathkit_Color___I___enum_ok((int64_t)velo__src."
              "items[velo__k])) {\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o.items = velo_cgalloc(&velo__out->velo__arena,"
                     "\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "        velo__o.items[velo__k] = velo_cg_slot_to_f64("
                     "velo__src->velo__items[velo__k]);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "        velo__o.items[velo__k] = mathkit_Point___I___out(\n"
              "            velo__out, velo__arena,\n"
              "            (const struct velo_user_Point *)(uintptr_t)"
              "velo__src->velo__items[velo__k],\n"
              "            velo__seen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "_Static_assert(_Generic(((struct mathkit_List_float *)0)"
                     "->items, double *: 1, default: 0),\n"
                     "               \"List[float]: the C mirror's element "
                     "type drifted from the unit's\");"));
    /* A struct's list FIELD goes through the list converter, with the map
     * for a struct element and without it otherwise. */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "    velo__o->items = mathkit_List_Point___I___in(velo__arena, "
              "velo__src->items, velo__seen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "    velo__o->tags = mathkit_List_str___I___in(velo__arena, "
              "velo__src->tags, velo__err);\n"));
    /* THE WRAPPER: a list return declares its zero FIRST and returns it on
     * every refusal; a list argument's in-copy; the out-copy with a map only
     * for a struct element. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "mathkit_heads(velo_export_arena_t *velo__out, struct "
                     "mathkit_List_Point ps, velo_export_err_t *velo__eout)\n"
                     "{\n"
                     "    struct mathkit_List_Point velo__o = {(struct "
                     "mathkit_Point **)0, 0};\n"
                     "    velo_export_err_clear(velo__eout);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "    velo_list_i64 *velo__a_ps = mathkit_List_Point___I___in("
              "velo__arena, ps, &velo__iseen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "    velo_list_i64 *velo__a_xs = mathkit_List_int___I___in("
              "velo__arena, xs, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "        velo__o = mathkit_List_float___I___out(velo__out, "
              "velo__r, &velo__ostatus);\n"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "            velo__o.items = NULL;\n"
                                      "            velo__o.len = 0;\n"));
}

/* gitea #350 S2, DEC-X-4: an IMPORTED module's type is `<stem>_<module>_<Type>`
 * in the public ABI — the case imports `ast`, so it goes through the real
 * loader (emit_lib_case parses one file and cannot). */
void
test_emit_lib_imported_struct_mirrors_carry_the_module(void)
{
    static char cbuf[262144];
    static char hbuf[32768];
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "emit_lib_emits_imported_struct_exports",
                       &loaded, &diag),
        diag.msg);
    FILE *cf = tmpfile();
    FILE *hf = tmpfile();
    TEST_ASSERT_NOT_NULL(cf);
    TEST_ASSERT_NOT_NULL(hf);
    velo_error_code_t rc = velo_lang_codegen_lib(loaded.merged, cf, hf,
                                                 "mathkit", "mathkit.h", &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    TEST_ASSERT_EQUAL_INT(0, fseek(cf, 0, SEEK_SET));
    size_t n = fread(cbuf, 1, sizeof cbuf - 1, cf);
    cbuf[n] = '\0';
    TEST_ASSERT_EQUAL_INT(0, fseek(hf, 0, SEEK_SET));
    n = fread(hbuf, 1, sizeof hbuf - 1, hf);
    hbuf[n] = '\0';
    fclose(cf);
    fclose(hf);
    velo_lang_loaded_free(&loaded);
    /* gitea #358: `Ident` (every curated Expr/Stmt member) now also carries
     * a trailing `pos: List[SourcePos]` field, so its mirror grows the
     * matching `struct mathkit_List_ast_SourcePos pos;` line -- the exact
     * shape that field's own `--emit-lib` export produces, not a
     * hand-picked one. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_ast_Ident {\n"
                                      "    velo_export_str_t name;\n"
                                      "    struct mathkit_List_ast_SourcePos "
                                      "pos;\n"
                                      "    int64_t builtin; /* a velo bool: "
                                      "0 or 1 */\n"
                                      "};"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "int64_t mathkit_ident_len(velo_export_arena_t "
                     "*velo__out, const struct mathkit_ast_Ident *i, "
                     "velo_export_err_t *velo__eout);"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "struct mathkit_ast_Ident *mathkit_mk_ident("
                     "velo_export_arena_t *velo__out, velo_export_str_t n, "
                     "velo_export_err_t *velo__eout);"));
    /* No mangling joint reaches the host, in the header or the mirror's
     * converters' public-facing halves. */
    TEST_ASSERT_NULL(strstr(hbuf, "___"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "mathkit_ast_Ident___I___in("));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "mathkit_ast_Ident___I___out("));
}

/* gitea #350 S4, DEC-X-6: a SUM crosses BY VALUE as a tagged union of
 * pointers to its variants' mirrors, its tag the variant's 1-BASED
 * DECLARATION ORDER (0 = None) — translated by the generated converters to
 * and from the unit's internal struct_index. The case declares TWO unrelated
 * structs FIRST, so `Circle`'s struct_index is 2 and `Rect`'s 3 while their
 * tags are 1 and 2: the two numberings differ for every variant, so an
 * untranslated (cast) tag would misread each, and the numbers pinned below
 * are the translated ones. The text pins the tag enum, the
 * union, the by-value signatures (parameter, return, field, list), the
 * converters' switches with their translated numbers, the NONE rule (`obj`
 * is the test), the unknown-tag `default:` fault, the map threading and the
 * variant-count _Static_assert; the behaviour is
 * tests/integration/test_lang_emit_lib.c's (the astpass fixture). */
void
test_emit_lib_sum_exports_mirror_the_variants(void)
{
    static char cbuf[262144];
    static char hbuf[32768];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_lib_case("emit_lib_emits_sum_exports", NULL,
                                        cbuf, sizeof cbuf, hbuf, sizeof hbuf));
    /* THE MIRROR: the tag enum and the tagged union, after the forward
     * declarations and before the list mirror / struct that holds one. */
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "/* The tag of a velo sum value: its variant's 1-based "
              "declaration order; 0 is None. */\n"
              "enum mathkit_Shape_tag {\n"
              "    mathkit_Shape_NONE = 0, /* a None value: as.* is NULL */\n"
              "    mathkit_Shape_Circle = 1,\n"
              "    mathkit_Shape_Rect = 2\n"
              "};\n"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_Shape {\n"
                                      "    enum mathkit_Shape_tag tag;\n"
                                      "    union {\n"
                                      "        struct mathkit_Circle *Circle;\n"
                                      "        struct mathkit_Rect *Rect;\n"
                                      "    } as;\n"
                                      "};\n"));
    const char *fwd = strstr(hbuf, "struct mathkit_Rect;\n");
    const char *sum = strstr(hbuf, "enum mathkit_Shape_tag {");
    const char *lst = strstr(hbuf, "struct mathkit_List_Shape {");
    const char *drw = strstr(hbuf, "struct mathkit_Drawing {");
    TEST_ASSERT_NOT_NULL(fwd);
    TEST_ASSERT_NOT_NULL(lst);
    TEST_ASSERT_NOT_NULL(drw);
    TEST_ASSERT_TRUE(fwd < sum && sum < lst && lst < drw);
    /* A List[sum] is an array of the BY-VALUE mirror; a sum FIELD is by
     * value. */
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_List_Shape {\n"
                                      "    struct mathkit_Shape *items;\n"
                                      "    int64_t len;\n"
                                      "};"));
    TEST_ASSERT_NOT_NULL(strstr(hbuf, "struct mathkit_Drawing {\n"
                                      "    struct mathkit_Shape main;\n"
                                      "    struct mathkit_List_Shape parts;\n"
                                      "};"));
    /* THE SIGNATURES: by value in both positions, behind the arena. */
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "int64_t mathkit_area(velo_export_arena_t *velo__out, "
              "struct mathkit_Shape s, velo_export_err_t *velo__eout);"));
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "struct mathkit_Shape mathkit_grow(velo_export_arena_t "
                     "*velo__out, struct mathkit_Shape s, velo_export_err_t "
                     "*velo__eout);"));
    TEST_ASSERT_NOT_NULL(strstr(
        hbuf, "struct mathkit_List_Shape mathkit_doubled(velo_export_arena_t "
              "*velo__out, struct mathkit_List_Shape ss, velo_export_err_t "
              "*velo__eout);"));
    TEST_ASSERT_NULL(strstr(hbuf, "velo_cgproto"));
    /* THE TRANSLATION, both ways: `Unrelated`/`AlsoUnrelated` are
     * struct_index 0 and 1, so Circle is 2 and Rect 3 internally while the
     * enum says 1 and 2. The in-converter writes struct_index under the
     * public tag's case; the out-converter cases on struct_index and writes
     * the public tag. A cast in either direction would read Circle as Rect. */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "static velo_cgproto\n"
              "mathkit_Shape___I___in(velo_arena_t *velo__arena, struct "
              "mathkit_Shape velo__src,\n"
              "    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)\n"
              "{\n"
              "    velo_cgproto velo__o = {VELO_CGPROTO_NONE_TAG, NULL};\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    case mathkit_Shape_NONE:\n"
                     "        return velo__o;\n"
                     "    case mathkit_Shape_Circle:\n"
                     "        velo__o.velo__obj = mathkit_Circle___I___in("
                     "velo__arena, velo__src.as.Circle,\n"
                     "                                     velo__seen, "
                     "velo__err);\n"
                     "        velo__o.velo__tag = velo__o.velo__obj != NULL ? "
                     "2 : VELO_CGPROTO_NONE_TAG;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    case mathkit_Shape_Rect:\n"
                     "        velo__o.velo__obj = mathkit_Rect___I___in("));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo__o.velo__obj != NULL ? 3 : VELO_CGPROTO_NONE_TAG;\n"
                     "        return velo__o;\n"
                     "    default:\n"
                     "        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\n"
                     "        return velo__o;\n"
                     "    }\n}\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "static struct mathkit_Shape\n"
              "mathkit_Shape___I___out(velo_export_arena_t *velo__out, "
              "velo_arena_t *velo__arena,\n"
              "    velo_cgproto velo__src, velo_cgptrmap *velo__seen,\n"
              "    velo_error_code_t *velo__err)\n"
              "{\n"
              "    struct mathkit_Shape velo__o = {mathkit_Shape_NONE, "
              "{NULL}};\n"
              "    if (velo__src.velo__obj == NULL || *velo__err != "
              "VELO_SUCCESS) {\n"
              "        return velo__o;\n"
              "    }\n"
              "    switch (velo__src.velo__tag) {\n"
              "    case 2:\n"
              "        velo__o.as.Circle = mathkit_Circle___I___out(\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "        velo__o.tag = velo__o.as.Circle != NULL ? "
                     "mathkit_Shape_Circle : mathkit_Shape_NONE;\n"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "    case 3:\n"
                                      "        velo__o.as.Rect = "
                                      "mathkit_Rect___I___out(\n"));
    /* THE COUNT PIN and the list converters' sum arms (the cell minted on the
     * way in, the slot dereferenced on the way out), threading the map. */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "_Static_assert((int)mathkit_Shape_Rect == 2,\n"
              "               \"Shape: the C mirror's tag enum drifted from "
              "the sum's variants\");\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "        velo__o->velo__items[velo__k] = "
        "(int64_t)(uintptr_t)velo_cgproto_cell(\n"
        "            velo__arena, mathkit_Shape___I___in(velo__arena, "
        "velo__src.items[velo__k],\n"
        "                                    velo__seen, velo__err));\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "        velo__o.items[velo__k] = mathkit_Shape___I___out(\n"
              "            velo__out, velo__arena,\n"
              "            velo_cgproto_slot_get(velo__src->velo__items["
              "velo__k]), velo__seen,\n"
              "            velo__err);\n"));
    /* The struct converters' sum arms and the wrapper's sum zero / in-copy /
     * out-copy. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    velo__o->main = mathkit_Shape___I___in("
                     "velo__arena, velo__src->main, "
                     "velo__seen, velo__err);\n"
                     "    velo__o->parts = mathkit_List_Shape___I___in("
                     "velo__arena, velo__src->parts, "
                     "velo__seen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "    struct mathkit_Shape velo__o = {mathkit_Shape_NONE, "
                     "{NULL}};\n"
                     "    velo_export_err_clear(velo__eout);\n"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "    velo_cgproto velo__a_s = "
                                      "mathkit_Shape___I___in(velo__arena, s, "
                                      "&velo__iseen, velo__err);\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "        velo__o = mathkit_Shape___I___out(velo__out, velo__arena, "
        "velo__r, &velo__oseen,\n"
        "                            &velo__ostatus);\n"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf,
                                "            velo__o.tag = "
                                "mathkit_Shape_NONE;\n"
                                "            velo__o.as.Circle = NULL;\n"));
    /* THE SUM TABLE (gitea #350 S5): the variants by PUBLIC tag (the same
     * 1-based declaration order the enum spells — `variants[tag - 1]`), the
     * `tag` / `as` offsets pinned on the mirror; a sum FIELD and a
     * List[sum] field name the sum table; every list mirror pins its layout
     * against velo_export_list_view_t. */
    TEST_ASSERT_NOT_NULL(
        strstr(hbuf, "extern const velo_export_sum_t mathkit_sum_Shape;\n"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "static const velo_export_shape_t *const "
                     "mathkit_Shape___I___variants[] = "
                     "{\n"
                     "    &mathkit_shape_Circle,\n"
                     "    &mathkit_shape_Rect,\n"
                     "};\n"
                     "const velo_export_sum_t mathkit_sum_Shape = {\"Shape\", "
                     "(uint32_t)sizeof(struct mathkit_Shape),\n"
                     "    (uint32_t)offsetof(struct mathkit_Shape, tag), "
                     "(uint32_t)sizeof(((struct mathkit_Shape *)0)->tag),\n"
                     "    (uint32_t)offsetof(struct mathkit_Shape, as), 2, "
                     "mathkit_Shape___I___variants};\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "    {\"main\", (uint32_t)offsetof(struct mathkit_Drawing, "
        "main), (uint32_t)sizeof(((struct mathkit_Drawing *)0)->main),\n"
        "     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &mathkit_sum_Shape, NULL},\n"
        "    {\"parts\", (uint32_t)offsetof(struct mathkit_Drawing, "
        "parts), (uint32_t)sizeof(((struct mathkit_Drawing *)0)->"
        "parts),\n"
        "     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, "
        "(uint32_t)sizeof(*((struct mathkit_Drawing *)0)->parts.items), "
        "NULL, &mathkit_sum_Shape, NULL},\n"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "_Static_assert(offsetof(struct mathkit_List_Shape, items) == "
              "offsetof(velo_export_list_view_t, items) &&\n"
              "               offsetof(struct mathkit_List_Shape, len) == "
              "offsetof(velo_export_list_view_t, len) &&\n"
              "               sizeof(struct mathkit_List_Shape) == "
              "sizeof(velo_export_list_view_t),\n"
              "               \"List[Shape]: the list mirror's layout drifted "
              "from velo_export_list_view_t\");\n"));
}

/* gitea #350 S4 (found live): an `@abi[prefix=...]` equal to the export STEM
 * makes the internal and exported symbols one C name — refused by name. */
void
test_emit_lib_rejects_an_abi_prefix_equal_to_the_stem(void)
{
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_rejects_abi_prefix_equal_to_stem",
                      "equals the file's stem", NULL, 0, NULL, 0));
    /* A sum whose variant is spelled `NONE` would mint `<stem>_<X>_NONE`
     * twice; a struct named `<X>_tag` beside a sum `X` would redefine the
     * tag enum's C tag (review finding): both refused by name. */
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_rejects_a_none_variant",
                      "would share the C tag constant 'mathkit_Shape_NONE'",
                      NULL, 0, NULL, 0));
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_rejects_a_sum_tag_mirror_collision",
                      "share the name 'mathkit_Shape_tag' (a struct and a "
                      "sum's tag enum)",
                      NULL, 0, NULL, 0));
    /* gitea #350 S5: a shape table is a public OBJECT (`<stem>_shape_<S>`,
     * `<stem>_sum_<X>`), in the same C namespace as the exports — an
     * `@export` task named `shape_Point` beside a struct `Point` would
     * redefine the table. Refused by name, both families. */
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_rejects_a_shape_table_collision",
                      "task 'shape_Point' would share the C name "
                      "'mathkit_shape_Point' with the shape table of the "
                      "struct 'Point'",
                      NULL, 0, NULL, 0));
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS,
        emit_lib_case("emit_lib_rejects_a_sum_table_collision",
                      "task 'sum_Shape' would share the C name "
                      "'mathkit_sum_Shape' with the shape table of the sum "
                      "'Shape'",
                      NULL, 0, NULL, 0));
    /* gitea #1051: every other name of C's ORDINARY namespace the header
     * spells (an export, an enum member, a sum tag constant, a shape table)
     * joins velo names with a single `_`, so two declarations can spell one;
     * each pair is refused naming both (R1-R7 of the issue's probe). Every
     * row asserts the WHOLE message, so one cut at VELO_LANG_EVAL_ERROR_MAX
     * fails here. */
    static const char *const ordinary[][2] = {
        {"emit_lib_rejects_an_enum_member_task_collision",
         "'@export' task 'E_M' would share the C name 'mathkit_E_M' with enum "
         "'E' member 'M': rename the task"},
        {"emit_lib_rejects_an_enum_member_collision",
         "'@export' reaches enum 'E' member 'M_N' and enum 'E_M' member 'N', "
         "both spelled 'mathkit_E_M_N' in C: rename one"},
        {"emit_lib_rejects_a_sum_tag_task_collision",
         "'@export' task 'Shape_Circle' would share the C name "
         "'mathkit_Shape_Circle' with sum 'Shape' variant 'Circle': rename the "
         "task"},
        {"emit_lib_rejects_a_sum_none_task_collision",
         "'@export' task 'Shape_NONE' would share the C name "
         "'mathkit_Shape_NONE' with the None tag of the sum 'Shape': rename "
         "the task"},
        {"emit_lib_rejects_a_sum_tag_collision",
         "'@export' reaches sum 'X' variant 'A_B' and sum 'X_A' variant 'B', "
         "both spelled 'mathkit_X_A_B' in C: rename one"},
        {"emit_lib_rejects_a_sum_tag_enum_member_collision",
         "'@export' reaches sum 'X' variant 'A_B' and enum 'X_A' member 'B', "
         "both spelled 'mathkit_X_A_B' in C: rename one"},
        {"emit_lib_rejects_an_enum_member_shape_table_collision",
         "'@export' reaches the shape table of the struct 'Point' and enum "
         "'shape' member 'Point', both spelled 'mathkit_shape_Point' in C: "
         "rename one"},
        {"emit_lib_rejects_a_name_holding_the_run",
         "'@export' reaches the enum '__I_', whose C name 'mathkit___I_' holds "
         "the reserved run '___': rename it"},
        {"emit_lib_rejects_a_member_joining_the_run",
         "'@export' reaches enum 'Colour_' member '_Bright_red', whose C name "
         "'mathkit_Colour___Bright_red' holds the reserved run '___': rename "
         "it"},
        {"emit_lib_rejects_a_long_collision_without_the_c_name",
         "'@export' reaches the shape table of the struct "
         "'AStructNameOfEight' and enum 'shape' "
         "member 'AStructNameOfEight', which share "
         "one C name: rename one"},
        {"emit_lib_rejects_an_export_holding_the_run",
         "'@export' reaches task '__Cl_RED', whose C name 'mathkit___Cl_RED' "
         "holds the reserved run '___': rename it"},
    };
    for (size_t i = 0; i < sizeof ordinary / sizeof ordinary[0]; i++) {
        TEST_ASSERT_NOT_EQUAL(
            VELO_SUCCESS,
            emit_lib_case(ordinary[i][0], ordinary[i][1], NULL, 0, NULL, 0));
    }
}

/* gitea #1051: a collision with an IMPORTED declaration names it with its
 * module and is positioned in the main module (the case's own line 7), never
 * at the imported file's line. Loaded, since the case imports. */
void
test_emit_lib_rejects_an_imported_collision_in_the_main_file(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen",
                       "emit_lib_rejects_an_imported_shape_table_collision",
                       &loaded, &diag),
        diag.msg);
    FILE *cf = tmpfile();
    FILE *hf = tmpfile();
    TEST_ASSERT_NOT_NULL(cf);
    TEST_ASSERT_NOT_NULL(hf);
    velo_error_code_t rc = velo_lang_codegen_lib(loaded.merged, cf, hf,
                                                 "mathkit", "mathkit.h", &diag);
    fclose(cf);
    fclose(hf);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg,
               "'@export' reaches enum 'shape' member 'ast_Ident' and the "
               "shape table of the struct 'ast.Ident', both spelled "
               "'mathkit_shape_ast_Ident' in C: rename one"),
        diag.msg);
    TEST_ASSERT_EQUAL_UINT32(7, diag.line);
    velo_lang_loaded_free(&loaded);
}

/* --- `--emit-module` (EMB3): the C-backend half of the module gate
 * ----------
 *
 * The sibling of the `--emit-lib` pair above, and the same split:
 * everything about the packaging that only this backend can know. There is
 * no checker half at all here, because there is no new attribute —
 * `--emit-module` reuses the ENTRY RULE (`main` is the module's task), so
 * the surface a checker would validate is one the checker already
 * validates.
 *
 * ONE output, so this helper has one buffer where emit_lib_case has two: a
 * module has no generated header. */
static velo_error_code_t
emit_module_case(const char *name, const char *want, char *cbuf, size_t ccap)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lexer_run(src, strlen(src), &toks), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, velo_parse(&toks, &prog, NULL),
                                  name);
    FILE *cf = tmpfile();
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_module(prog, cf, "vkit", &diag);
    if (want != NULL) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
    }
    if (cbuf != NULL) {
        TEST_ASSERT_EQUAL_INT(0, fseek(cf, 0, SEEK_SET));
        size_t n = fread(cbuf, 1, ccap - 1, cf);
        cbuf[n] = '\0';
    }
    fclose(cf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return rc;
}

void
test_emit_module_gate(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        emit_module_case("emit_module_packages_an_async_main", NULL, NULL, 0));
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS, emit_module_case("emit_module_rejects_parking_emit",
                                       "using `Emit`", NULL, 0));
    {
        static char tbuf[65536];
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            emit_module_case("emit_module_packages_an_entry_name_twin", NULL,
                             tbuf, sizeof tbuf));
        /* The user's `go_run` and the entry's run_fn are two symbols. */
        TEST_ASSERT_NOT_NULL(strstr(tbuf, "velo_user_go_run(void)"));
        TEST_ASSERT_NOT_NULL(
            strstr(tbuf, "velo_user_go___I___run(velo_task_header_t"));
    }
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        emit_module_case("emit_module_rejects_emit_in_a_second_entry",
                         "using `Emit`", NULL, 0));
#if VELO_CG_RUNS
    assert_codegen("module_task_beside_main");
#endif
    {
        static char cbuf[65536];
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              emit_module_case("emit_module_lists_its_tasks",
                                               NULL, cbuf, sizeof cbuf));
        TEST_ASSERT_NOT_NULL(strstr(cbuf, ".task_count = 2,"));
        TEST_ASSERT_NOT_NULL(
            strstr(cbuf, "{\"go\", velo__module_vkit_go_make}"));
    }
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS, emit_module_case("emit_module_rejects_an_export",
                                       "two different packagings", NULL, 0));
    /* A file with no `main` at all is refused by the ENTRY RULE, which
     * module mode shares with `--emit-c` rather than restating — so the
     * wording under test is that rule's, and reusing an existing library
     * case is the point: a second copy of "the module's task is main" is
     * what this asserts is absent. */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS,
                              emit_module_case("emit_lib_needs_an_export",
                                               "needs a `main` task", NULL, 0));
    /* THE POSITIVE ROW, without which a `--emit-module` that refused
     * everything would pass all three above. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        emit_module_case("emit_module_packages_a_sync_main", NULL, NULL, 0));
    /* THE SECOND POSITIVE ROW (gitea #286): `main(args: List[str])` used to
     * decline unconditionally under module mode (program_is_native's own
     * gate) — this is the claim that it no longer does. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        emit_module_case("emit_module_packages_a_list_main", NULL, NULL, 0));
}

/* The emitted module surface, read as TEXT. What it does at RUN time —
 * mint, register, dispatch inside the real shell — is
 * tests/integration/test_shell_velo_command.c's, because only a real
 * compile and run can say so. What is here is the shape a linker and the
 * loader depend on and neither can check: the manifest's SYMBOL NAME (which
 * src/CMakeLists.txt's generated registration unit declares independently)
 * and the fact that the unit is still `--emit-c`'s. */
void
test_emit_module_emits_a_manifest(void)
{
    static char cbuf[65536];
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          emit_module_case("emit_module_packages_a_sync_main",
                                           NULL, cbuf, sizeof cbuf));
    /* The manifest macro carries the NAME the emitter was given, so the
     * symbol is `velo_module_vkit` — the very spelling the CMake-generated
     * static registration unit writes `extern` for. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "VELO_MODULE(vkit, 0, 1, 0, \"vkit\""));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "#include \"velo/lang/cgmodule.h\""));
    /* The task is named for the velo task it mints, not for the module. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "{\"main\", velo__module_vkit_main_make}"));
    /* The factory is the driver boot's first three steps and NOT its
     * fourth: an engine here would be the module owning what the caller
     * must own. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo_task_header_init(&velo__t->"
                     "velo__header, 'U', velo_user_main___I___run)"));
    TEST_ASSERT_NULL_MESSAGE(strstr(cbuf, "velo_cg_run_task"),
                             "a factory must not boot an engine");
    /* Still `--emit-c`'s unit: the entry task and its driver contract are
     * present, which is what makes the two modes diffable. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "VELO_CG_MAIN_KIND"));
    /* A `main()` module VOIDS the line rather than dropping it silently,
     * and carries no member to put one in — the negative half of the pair
     * below. Without it, a factory that had started copying unconditionally
     * would emit a member no `main()` entry ever reads and nothing here
     * would notice. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "(void)velo__args;"));
    TEST_ASSERT_NULL_MESSAGE(strstr(cbuf, "const char *velo__args;"),
                             "a `main()` module needs no argument member");
    /* RESTORED: these two were this case's last assertions and an insertion
     * below took them as trailing context — the comment/context-stealing
     * edit hazard, here costing the `main()` fixture its entry-task and
     * no-export-leak checks while the copies in the new function asserted
     * them for a DIFFERENT fixture. They hold for both, so both keep them.
     */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_user_main___I___task_t"));
    /* No export surface leaked in from the sibling mode. */
    TEST_ASSERT_NULL(strstr(cbuf, "velo_export_err_t"));
}

/* EMB5: a `--emit-module` entry that DECLARES `args: str` gets a factory
 * which copies the caller's line into the task's own allocation.
 *
 * READ AS TEXT, because the properties that matter here are ones a run
 * cannot distinguish. A factory that ALIASED the borrowed pointer produces
 * byte- identical output on every run where the caller's buffer happens to
 * outlive the task — which, in a test that keeps its own string alive, is
 * every run. The lifetime pin lives in
 * tests/integration/test_shell_velo_command.c, where the buffer is freed on
 * purpose; what this asserts is the SHAPE that makes that pin's success
 * mean something: one allocation sized for the struct plus the bytes, a
 * memcpy into it, and the member set from it.
 *
 * The trailing-bytes layout is asserted literally (`(char *)(velo__t + 1)`)
 * for the same reason: it is what makes `free(task)` reclaim the copy on
 * every destroy path, including the ones that never reach the task's
 * terminate. A separate malloc would run and pass and leak. */
void
test_emit_module_copies_the_argument_line(void)
{
    static char cbuf[65536];
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, emit_module_case("emit_module_passes_the_argument_line",
                                       NULL, cbuf, sizeof cbuf));
    /* NULL normalizes to the empty line — the shell passes NULL for a bare
     * command word, and an entry that asked for a line must never see a
     * null.
     */
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf,
        "const char *velo__src = velo__args != NULL ? velo__args : \"\""));
    /* ONE allocation, sized for the struct AND the bytes. */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "calloc(1, sizeof *velo__t + velo__n + 1)"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "char *velo__buf = (char *)(velo__t + 1)"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "memcpy(velo__buf, velo__src, velo__n + 1)"));
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo__t->velo__args = velo__buf"));
    /* The member the copy fills, and the prologue that reads it through the
     * backend's ONE C-string-crossing helper. MEMBER, FILL and READ are one
     * set — a member emitted on one condition and read on another is this
     * backend's most expensive recorded defect class. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "const char *velo__args;"));
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo_cg_extern_str(velo__arena, velo__t->velo__args)"));
    /* And NOT the program-mode source: a module's line comes from its
     * caller, never from the host process's own command line. */
    TEST_ASSERT_NULL_MESSAGE(
        strstr(cbuf, "velo_os_args_line"),
        "a module must not read the host process's command line");
    TEST_ASSERT_NULL_MESSAGE(strstr(cbuf, "(void)velo__args;"),
                             "the line is used, so it must not be voided");
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_user_main___I___task_t"));
    /* No export surface leaked in from the sibling mode. */
    TEST_ASSERT_NULL(strstr(cbuf, "velo_export_err_t"));
}

/* The MODULE half of `main(args: List[str])` (gitea #125/#286): read as
 * TEXT, for the same reason test_emit_module_copies_the_argument_line is —
 * a run cannot tell a tokenize-from-one-string list apart from a
 * copy-each-OS-argv list (entry_args_list's own case, PROGRAM mode) when
 * both land on the same words, so only the emitted C can show WHICH
 * function the module's own prologue calls. Until gitea #286 this shape did
 * not compile at all under `--emit-module` — test_emit_module_gate's
 * positive row is the claim that it now does; this is the claim about WHAT
 * it compiles to. */
void
test_emit_module_tokenizes_the_argument_line(void)
{
    static char cbuf[65536];
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        emit_module_case("emit_module_tokenizes_the_argument_line", NULL, cbuf,
                         sizeof cbuf));
    /* The FACTORY's member is the SAME raw-line member the `str` form uses —
     * the factory does not know or care which shape the entry wants, only
     * the entry's own prologue does. */
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "const char *velo__args;"));
    TEST_ASSERT_NOT_NULL(strstr(
        cbuf, "const char *velo__src = velo__args != NULL ? velo__args : "
              "\"\""));
    TEST_ASSERT_NULL_MESSAGE(strstr(cbuf, "(void)velo__args;"),
                             "the line is used, so the factory must not "
                             "void its own parameter");
    /* The ENTRY's prologue TOKENIZES that member — the module-mode-only
     * function this slice adds — rather than copying it whole (the `str`
     * form's helper) or reading the program-mode OS argv (the shape
     * emit_module_gate's async refusal already keeps out of module mode
     * entirely, so it could never appear here, but a regression that fell
     * through to it would compile and print the wrong thing rather than
     * fail to build, which is exactly the class this line guards). */
    TEST_ASSERT_NOT_NULL(
        strstr(cbuf, "velo_list_i64 *args = velo_cg_tokenize_list(velo__arena, "
                     "velo__t->velo__args)"));
    TEST_ASSERT_NULL_MESSAGE(
        strstr(cbuf, "velo_cg_extern_str(velo__arena, velo__t->velo__args)"),
        "a List[str] entry must not copy the line through the str helper");
    TEST_ASSERT_NULL_MESSAGE(strstr(cbuf, "velo_os_argc"),
                             "a module must not read the host process's own "
                             "argv");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(cbuf, "velo_os_args_line"),
        "a module must not read the host process's command line");
    TEST_ASSERT_NOT_NULL(strstr(cbuf, "velo_user_main___I___task_t"));
    /* No export surface leaked in from the sibling mode. */
    TEST_ASSERT_NULL(strstr(cbuf, "velo_export_err_t"));
}

/* gitea #121 model.velo cases: assert_codegen_loaded_pure and
 * assert_case_vm_int exist only where the harness runs (VELO_CG_RUNS). */
#if VELO_CG_RUNS
/* The `model` stdlib module (gitea #121, classifier epic slice C13): save/
 * load a model file. Every case's own expected VM answer is 0 (a clean
 * round trip, or the correct error class firing) — assert_codegen alone
 * cannot give that, since a bug shared by both backends would still agree
 * with itself; assert_case_vm_int pins the independent expectation.
 * Temp files are the `velo_model_*.tmp` convention (`user_task_shadows_
 * builtin`'s own doc, above): written into the CWD (`build/tests/unit`
 * under ctest) and removed here, not by the .velo program (the language has
 * no file-delete builtin). */
void
test_codegen_model_round_trip(void)
{
    assert_codegen_loaded_pure("model_round_trip");
    assert_case_vm_int("model_round_trip", 0);
    (void)remove("velo_model_rt.tmp");
}

void
test_codegen_model_round_trip_dtypes(void)
{
    assert_codegen_loaded_pure("model_round_trip_f16");
    assert_case_vm_int("model_round_trip_f16", 0);
    (void)remove("velo_model_f16.tmp");
    assert_codegen_loaded_pure("model_round_trip_bf16");
    assert_case_vm_int("model_round_trip_bf16", 0);
    (void)remove("velo_model_bf16.tmp");
    assert_codegen_loaded_pure("model_round_trip_f64");
    assert_case_vm_int("model_round_trip_f64", 0);
    (void)remove("velo_model_f64.tmp");
}

void
test_codegen_model_empty_vocab(void)
{
    assert_codegen_loaded_pure("model_empty_vocab");
    assert_case_vm_int("model_empty_vocab", 0);
    (void)remove("velo_model_empty_vocab.tmp");
}

/* Every ModelError/IoError class the format can raise, each with its own
 * fixture — a missing path, a bad magic line, a section header whose
 * redundant count disagrees with its extents, a hand-edited non-numeric
 * element, and a file cut short. */
void
test_codegen_model_error_classes(void)
{
    assert_codegen_loaded_pure("model_error_missing_file");
    assert_case_vm_int("model_error_missing_file", 0);

    assert_codegen_loaded_pure("model_error_bad_magic");
    assert_case_vm_int("model_error_bad_magic", 0);
    (void)remove("velo_model_bad_magic.tmp");

    assert_codegen_loaded_pure("model_error_count_mismatch");
    assert_case_vm_int("model_error_count_mismatch", 0);
    (void)remove("velo_model_cm_good.tmp");
    (void)remove("velo_model_cm_bad.tmp");

    assert_codegen_loaded_pure("model_error_nonnumeric");
    assert_case_vm_int("model_error_nonnumeric", 0);
    (void)remove("velo_model_nn_good.tmp");
    (void)remove("velo_model_nn_bad.tmp");

    assert_codegen_loaded_pure("model_error_truncated");
    assert_case_vm_int("model_error_truncated", 0);
    (void)remove("velo_model_tr_good.tmp");
    (void)remove("velo_model_tr_bad.tmp");
}

/* [1000, 64] -- classifier_train.velo's own weight shape (matching the
 * @grad epic's C7 cross-oracle case) -- the "seconds, not minutes" timing
 * sanity for a format that writes one `str(float)` line per element. */
void
test_codegen_model_round_trip_1000x64(void)
{
    assert_codegen_loaded_pure("model_round_trip_1000x64");
    assert_case_vm_int("model_round_trip_1000x64", 0);
    (void)remove("velo_model_big.tmp");
}

/* Review findings on 31cae864 (gitea #121, classifier epic C13): a zero or
 * negative extent whose product still satisfies the count check must be a
 * ModelError, never the uncatchable Array/Tensor-construction fault; and a
 * CRLF-saved file must load identically to an LF one (a vocab term is the
 * silent-corruption case -- int()/float() happen to catch a numeric field,
 * but nothing previously caught a `"foo\r"` term). */
void
test_codegen_model_extent_validation(void)
{
    assert_codegen_loaded_pure("model_error_zero_extent");
    assert_case_vm_int("model_error_zero_extent", 0);
    (void)remove("velo_model_ze_good.tmp");
    (void)remove("velo_model_ze_bad.tmp");

    assert_codegen_loaded_pure("model_error_negative_extent");
    assert_case_vm_int("model_error_negative_extent", 0);
    (void)remove("velo_model_ne_good.tmp");
    (void)remove("velo_model_ne_bad.tmp");
}

void
test_codegen_model_round_trip_crlf(void)
{
    assert_codegen_loaded_pure("model_round_trip_crlf");
    assert_case_vm_int("model_round_trip_crlf", 0);
    (void)remove("velo_model_crlf.tmp");
}

/* NaN/+-inf/-0.0/an F32 denormal/F32-max, compared by str() rather than ==
 * (NaN is never == to itself, so == would misread a CORRECT round trip as a
 * mismatch). */
void
test_codegen_model_round_trip_special_values(void)
{
    assert_codegen_loaded_pure("model_round_trip_special_values");
    assert_case_vm_int("model_round_trip_special_values", 0);
    (void)remove("velo_model_special.tmp");
}
#endif /* VELO_CG_RUNS: the model.velo cases */

/* gitea #122 datasets.velo cases: assert_codegen_loaded_pure and
 * assert_case_vm_int exist only where the harness runs (VELO_CG_RUNS). */
#if VELO_CG_RUNS
/* The `datasets` stdlib module (gitea #122, classifier epic slice C14): a
 * delimited reader, a tokenizer, a bag-of-words vectorizer, a label
 * encoder, and a seeded train/test split. Every case's own expected VM
 * answer is 0 -- assert_codegen alone only proves the two backends agree,
 * and a bug shared by both (a wrong SplitMix64 constant, a shared
 * off-by-one) would still agree with itself; assert_case_vm_int pins the
 * independent, hand-computed expectation. Temp files follow the
 * `velo_datasets_*.tmp` convention (see model.velo's own doc, above):
 * written into the CWD and removed here, not by the .velo program (the
 * language has no file-delete builtin). */
void
test_codegen_datasets_vectorize_counts(void)
{
    assert_codegen_loaded_pure("classifier_vectorize_counts");
    assert_case_vm_int("classifier_vectorize_counts", 0);
}

/* SplitMix64 Fisher-Yates determinism (DEC-CLS-6): the permutation's first
 * five entries for n=10/seed=7 are pinned as the ABSOLUTE constants
 * [3, 1, 5, 8, 0], independently confirmed against a direct run of
 * random.velo before this case was written (see the case's own docstring
 * in tests/lang_cases/codegen/). */
void
test_codegen_datasets_split_deterministic(void)
{
    assert_codegen_loaded_pure("classifier_split_deterministic");
    assert_case_vm_int("classifier_split_deterministic", 0);
}

void
test_codegen_datasets_read_delimited_basic(void)
{
    assert_codegen_loaded_pure("datasets_read_delimited_basic");
    assert_case_vm_int("datasets_read_delimited_basic", 0);
    (void)remove("velo_datasets_rdb.tmp");
}

/* Review finding (gitea #122, D-DS5): lines(f) does not strip a trailing
 * \r, so a CRLF-saved file would leave one on the LAST field of every row
 * without read_delimited's own _strip_cr. Same fixture as the basic case
 * above, CRLF-terminated, every field checked absolutely. */
void
test_codegen_datasets_read_delimited_crlf(void)
{
    assert_codegen_loaded_pure("datasets_read_delimited_crlf");
    assert_case_vm_int("datasets_read_delimited_crlf", 0);
    (void)remove("velo_datasets_rdc.tmp");
}

/* No quoting: a row whose text contains a literal separator inside what
 * looks like quotes still splits on it -- pinned as a ragged-row
 * DataError when a header is present (datasets.velo's own delta note). */
void
test_codegen_datasets_read_delimited_ragged_row(void)
{
    assert_codegen_loaded_pure("datasets_read_delimited_ragged_row");
    assert_case_vm_int("datasets_read_delimited_ragged_row", 0);
    (void)remove("velo_datasets_rrr.tmp");
}

/* Review finding (gitea #122, D-DS6): the same ragged-row check now fires
 * with NO header too, using the first data row as the baseline. */
void
test_codegen_datasets_read_delimited_ragged_row_no_header(void)
{
    assert_codegen_loaded_pure("datasets_read_delimited_ragged_row_no_header");
    assert_case_vm_int("datasets_read_delimited_ragged_row_no_header", 0);
    (void)remove("velo_datasets_rrn.tmp");
}

/* Review finding (gitea #122): tokenize()'s own docstring must say
 * non-ASCII UTF-8 splits BYTE-WISE, not at the codepoint boundary. */
void
test_codegen_datasets_tokenize_utf8_bytewise(void)
{
    assert_codegen_loaded_pure("datasets_tokenize_utf8_bytewise");
    assert_case_vm_int("datasets_tokenize_utf8_bytewise", 0);
}

void
test_codegen_datasets_read_delimited_missing_file(void)
{
    assert_codegen_loaded_pure("datasets_read_delimited_missing_file");
    assert_case_vm_int("datasets_read_delimited_missing_file", 0);
}

void
test_codegen_datasets_tokenize_edges(void)
{
    assert_codegen_loaded_pure("datasets_tokenize_edges");
    assert_case_vm_int("datasets_tokenize_edges", 0);
}

void
test_codegen_datasets_encode_labels(void)
{
    assert_codegen_loaded_pure("datasets_encode_labels");
    assert_case_vm_int("datasets_encode_labels", 0);
}

void
test_codegen_datasets_split_test_frac_empties_a_side(void)
{
    assert_codegen_loaded_pure("datasets_split_test_frac_empties_a_side");
    assert_case_vm_int("datasets_split_test_frac_empties_a_side", 0);
}

/* load -> tokenize -> vocab -> vectorize -> split, over a small embedded
 * corpus (never the vendored sample -- a ctest case is self-contained;
 * examples/datasets_demo.velo runs the same pipeline against
 * examples/data/sms_sample.tsv). */
void
test_codegen_datasets_pipeline_end_to_end(void)
{
    assert_codegen_loaded_pure("datasets_pipeline_end_to_end");
    assert_case_vm_int("datasets_pipeline_end_to_end", 0);
    (void)remove("velo_datasets_e2e.tmp");
}

/* One SGD step of `classifier_train.velo`'s own `logistic_loss` (gitea
 * #109, classifier epic slice C18): assert_codegen_loaded_pure proves the
 * step is bit-identical on both backends (the property an exact training
 * transcript, DEC-CLS-6, depends on), and assert_case_vm_int's 0 is
 * independently earned -- the case's own body cross-checks the analytic
 * gradient against a central difference before ever computing the SGD
 * step. See the case's own docstring in tests/lang_cases/codegen/. */
void
test_codegen_classifier_logistic_step_exact(void)
{
    assert_codegen_loaded_pure("classifier_logistic_step_exact");
    assert_case_vm_int("classifier_logistic_step_exact", 0);
}

/* gitea #185 (DEC-TM-17): section 1.4's own `logistic_loss`/`mlp_loss`
 * bodies, VERBATIM -- `n = float(len(x))` computed inside the `@grad`
 * body rather than passed in as a parameter. Each case cross-checks the
 * verbatim spelling against the parameter-passing one bit-for-bit
 * WITHIN itself (see each case's own docstring in
 * tests/lang_cases/codegen/ for the encoding); `assert_case_vm_int`'s
 * 1 is the independent value assertion `assert_codegen_loaded_pure`
 * alone cannot give (both backends run the identical macro-expanded
 * program, so a shared wrong answer would otherwise pass silently — the
 * `assert_codegen`-is-blind lesson this suite already carries for
 * `classifier_logistic_step_exact`, above). */
void
test_codegen_classifier_section14_cross_oracle(void)
{
    assert_codegen_loaded_pure("classifier_logistic_section14_cross_oracle");
    assert_case_vm_int("classifier_logistic_section14_cross_oracle", 1);
    assert_codegen_loaded_pure("classifier_mlp_section14_cross_oracle");
    assert_case_vm_int("classifier_mlp_section14_cross_oracle", 1);
}

/* gitea #185 (DEC-TM-17) sweep: every admitted non-differentiable scalar
 * constant call shape (`len(x)`, `float(int(len(x)))`, a constant used as
 * a broadcast source, a constant used twice, and the bare `float(3)`
 * shape with no `len()` at all), each bit-exact by hand. See each case's
 * own docstring in tests/lang_cases/codegen/ for the derivation. */
void
test_codegen_grad_const_call_sweep(void)
{
    assert_codegen_loaded_pure("grad_const_call_sweep_exact");
    assert_case_vm_int("grad_const_call_sweep_exact", 1);
    assert_codegen_loaded_pure("grad_const_call_float_literal_exact");
    assert_case_vm_int("grad_const_call_float_literal_exact", 1);
}

/* gitea #186 (DEC-TM-18): section 1.4's own `logistic_loss`/`mlp_loss`
 * bodies, now FULLY VERBATIM -- `m = 0.0 - s` written directly, with no
 * `zero: float = 0.0` local -- cross-checked bit-for-bit against the SAME
 * body spelled with the `zero`-local workaround D-CT11 named. Same
 * "assert_codegen is blind to a shared wrong answer" argument as
 * test_codegen_classifier_section14_cross_oracle above: both backends run
 * the identical macro-expanded program, so assert_case_vm_int's 1 is the
 * independent value assertion the differential alone cannot give. */
void
test_codegen_classifier_literal_scalar_cross_oracle(void)
{
    assert_codegen_loaded_pure(
        "classifier_logistic_literal_scalar_cross_oracle");
    assert_case_vm_int("classifier_logistic_literal_scalar_cross_oracle", 1);
    assert_codegen_loaded_pure("classifier_mlp_literal_scalar_cross_oracle");
    assert_case_vm_int("classifier_mlp_literal_scalar_cross_oracle", 1);
}

/* gitea #186 (DEC-TM-18) sweep: every newly admitted scalar-scalar
 * "literal OP scalar body-local" shape, each bit-exact by hand -- `+`/`-`
 * in both orders, `*` in both orders, `/`'s two DIFFERENT-shaped orders
 * (dividend vs divisor adjoint), a literal combined with a #185 constant
 * call beside a genuinely tracked scalar in the same reverse sweep, and an
 * `Int` literal widening against a `float` scalar. See each case's own
 * docstring in tests/lang_cases/codegen/ for the derivation. */
void
test_codegen_grad_literal_scalar_sweep(void)
{
    assert_codegen_loaded_pure("grad_literal_scalar_add_sub_exact");
    assert_case_vm_int("grad_literal_scalar_add_sub_exact", 1);
    assert_codegen_loaded_pure("grad_literal_scalar_mul_exact");
    assert_case_vm_int("grad_literal_scalar_mul_exact", 1);
    assert_codegen_loaded_pure("grad_literal_scalar_div_exact");
    assert_case_vm_int("grad_literal_scalar_div_exact", 1);
    assert_codegen_loaded_pure("grad_literal_scalar_const_call_exact");
    assert_case_vm_int("grad_literal_scalar_const_call_exact", 1);
    assert_codegen_loaded_pure("grad_literal_scalar_int_widen_exact");
    assert_case_vm_int("grad_literal_scalar_int_widen_exact", 1);
}

/* gitea #204 (docs/tensor-macro-design.md section 17): `@tensor_opt`,
 * a velo `@macro` (stdlib/tensoropt.velo) performing ONLY common-
 * subexpression elimination over pure elementwise tensor arithmetic.
 * Constant folding, dead-code elimination and a syntactic type-
 * inference environment were all REMOVED after four independent
 * review rounds found 21 soundness findings across them (see the
 * module's own header and the design doc's "lessons for a future
 * rebuild" section) -- CSE alone is sound by construction over a
 * closed leaf/operator/scope restriction, argued in both places.
 * Because the macro rewrites source before either backend sees it, a
 * wrong rewrite is invisible to the ordinary VM/native parity suite,
 * so the correctness pin is "macro vs no-macro": each case's own
 * `main` calls both the decorated task and its `_opt` sibling with
 * the SAME data and asserts the two results are bit-identical,
 * checked on BOTH backends (`assert_case_vm_int` for the VM,
 * `assert_codegen_loaded_pure` cross-checking native against the
 * VM). One case is POSITIVE (the pass actually fires and the answer
 * is still right); the rest are NEGATIVE (a shape CSE must NOT touch
 * -- an impure duplicate, a reassigned leaf, an in-place mutation, an
 * unannotated downstream read poisoning the whole block's risky
 * suffix, any control flow present anywhere, a hygiene collision),
 * pinned the same way -- a wrong decline (or a wrong merge) would
 * also show up as this comparison disagreeing, so these are not
 * vacuous. */
void
test_codegen_tensor_opt_macro_equivalence(void)
{
    assert_codegen_loaded_pure("tensor_opt_cse_fires_exact");
    assert_case_vm_int("tensor_opt_cse_fires_exact", 1);
    assert_codegen_loaded_pure("tensor_opt_impure_dup_not_merged_exact");
    assert_case_vm_int("tensor_opt_impure_dup_not_merged_exact", 1);
    assert_codegen_loaded_pure("tensor_opt_self_reassign_not_merged_exact");
    assert_case_vm_int("tensor_opt_self_reassign_not_merged_exact", 1);
    assert_codegen_loaded_pure("tensor_opt_mutated_not_merged_exact");
    assert_case_vm_int("tensor_opt_mutated_not_merged_exact", 1);
    assert_codegen_loaded_pure(
        "tensor_opt_untyped_result_declines_whole_exact");
    assert_case_vm_int("tensor_opt_untyped_result_declines_whole_exact", 1);
    assert_codegen_loaded_pure(
        "tensor_opt_control_flow_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_control_flow_declines_whole_task_exact", 1);
    assert_codegen_loaded_pure("tensor_opt_hygienic_temp_name_exact");
    assert_case_vm_int("tensor_opt_hygienic_temp_name_exact", 1);
}

/* The ABSOLUTE EFFECT pins the issue asks for: count the generated C
 * text itself (not merely that the ANSWER agrees, which the
 * equivalence sweep above already pins) to prove CSE actually DID
 * something where it should, and genuinely did NOTHING (left the
 * body byte-shaped exactly like the undecorated original, modulo the
 * sibling's own name) where it should decline. Each reads the `_opt`
 * sibling's OWN function body, isolated by finding its signature and
 * scanning only from there to the end of the buffer -- safe here
 * because every case below emits the sibling LAST (after the
 * undecorated original) and `main` itself never spells the kernel
 * text being counted. */
static void
assert_opt_body_contains_count(const char *case_name, const char *sib_sig,
                               const char *needle, int expect)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", case_name, &loaded, &diag),
        diag.msg);
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t cdiag;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(loaded.merged, mem, &cdiag),
        cdiag.msg);
    velo_close_memstream(mem, &buf, &len);
    const char *sib = strstr(buf, sib_sig);
    TEST_ASSERT_NOT_NULL_MESSAGE(sib, buf);
    TEST_ASSERT_EQUAL_INT_MESSAGE(expect, count_occurrences(sib, needle), buf);
    free(buf);
    velo_lang_loaded_free(&loaded);
}

void
test_codegen_tensor_opt_cse_absolute_one_kernel(void)
{
    /* `cse_calc_opt` computes `a * b` ONCE: the merged multiply plus
     * the final `x + y` add is 2 total `velo_cgtensor_binop(` calls,
     * vs. 3 in the undecorated original (checked by
     * `assert_codegen_loaded_pure`/`assert_case_vm_int` above via the
     * VM comparison) -- this pin is what tells "CSE fired" apart from
     * "CSE declined but the answer still happens to match". */
    assert_opt_body_contains_count("tensor_opt_cse_fires_exact",
                                   "\nvelo_user_cse_calc_opt(",
                                   "velo_cgtensor_binop(", 2);
}

void
test_codegen_tensor_opt_impure_not_merged_absolute(void)
{
    /* `noisy` must still be called TWICE in the opt sibling -- a call
     * is never in the CSE whitelist, so merging it would be a
     * soundness break this absolute pin exists to catch even if a
     * future change to `noisy`'s body happened to make the VM/native
     * comparison above pass by coincidence. */
    assert_opt_body_contains_count("tensor_opt_impure_dup_not_merged_exact",
                                   "\nvelo_user_impure_dup_opt(",
                                   "velo_user_noisy(", 2);
}

void
test_codegen_tensor_opt_untyped_result_absolute_untouched(void)
{
    /* `a * b` still appears TWICE (unmerged): the final `return x +
     * y` reads two unannotated names, which conservatively poisons
     * the whole block's risky suffix and blocks every candidate in
     * it, not only the statement that reads them. */
    assert_opt_body_contains_count(
        "tensor_opt_untyped_result_declines_whole_exact",
        "\nvelo_user_untyped_result_opt(", "velo_cgtensor_binop(", 3);
}

void
test_codegen_tensor_opt_control_flow_absolute_untouched(void)
{
    /* A task with ANY control-flow statement anywhere in its top-
     * level body is left COMPLETELY untouched -- the kernel call
     * must still appear THREE times (two unmerged `a * b` plus the
     * final `x + y`) in the opt sibling, proving the whole task (not
     * merely the pair straddling the `if`) was skipped. */
    assert_opt_body_contains_count(
        "tensor_opt_control_flow_declines_whole_task_exact",
        "\nvelo_user_control_flow_opt(", "velo_cgtensor_binop(", 3);
}

void
test_codegen_tensor_opt_hygienic_name_absolute(void)
{
    /* The caller's own `topt_cse_1` local must survive unrenamed
     * (declaration + reassignment + its one use site = 3 occurrences
     * of the substring), and this macro's own minted temp must still
     * fire under a DIFFERENT name (`topt_cse_2`, skipped past the
     * collision) -- `a * b` merges to ONE kernel call, `x + y` is the
     * other, so 2 total `velo_cgtensor_binop(` calls, proving the
     * collision was avoided rather than merely not crashing. */
    assert_opt_body_contains_count("tensor_opt_hygienic_temp_name_exact",
                                   "\nvelo_user_hygiene_opt(", "topt_cse_1", 3);
    assert_opt_body_contains_count("tensor_opt_hygienic_temp_name_exact",
                                   "\nvelo_user_hygiene_opt(",
                                   "velo_cgtensor_binop(", 2);
}

/* gitea #204 post-ship review (docs/tensor-macro-design.md section 17):
 * TIGHTENING FIXES for findings D2 and D3 -- the macro may only do LESS
 * than before, never more. Both pins follow the same "macro vs no-macro"
 * equivalence pattern as the sweep above, plus an absolute pin proving
 * the decline is REAL (the otherwise-mergeable pair survives unmerged),
 * not merely an answer that happens to still match. */
void
test_codegen_tensor_opt_param_shadow_macro_equivalence(void)
{
    assert_codegen_loaded_pure(
        "tensor_opt_param_shadow_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_param_shadow_declines_whole_task_exact", 1);
}

void
test_codegen_tensor_opt_param_shadow_absolute_untouched(void)
{
    /* `a + 1` still appears TWICE (unmerged) in the `_opt` sibling: a
     * `Let` that shadows the task's own parameter `a` disqualifies the
     * WHOLE task UNCONDITIONALLY, even though no read of `a` precedes
     * the shadow here, so merging `p`/`q` would in fact have been safe
     * -- the gate does not try to tell that apart from the unsafe case
     * (gitea #204 review finding D3). */
    assert_opt_body_contains_count(
        "tensor_opt_param_shadow_declines_whole_task_exact",
        "\nvelo_user_param_shadow_opt(", "velo_lang_iadd(a, ((int64_t)1))", 2);
}

/* gitea #355: the general read-before-a-shadowing-`Let` hazard, now that
 * sibling reification no longer fails outright on it (fixed in
 * typecheck_macro.c, macro_item_binder_is_outer_name). Same "macro vs
 * no-macro equivalence" + absolute-untouched pattern as the param_shadow
 * pair above, over the module-const and self-initializer shapes
 * docs/tensor-macro-design.md section 17.2/17.7 names. */
void
test_codegen_tensor_opt_const_shadow_read_before_let_macro_equivalence(void)
{
    assert_codegen_loaded_pure(
        "tensor_opt_const_shadow_read_before_let_declines_whole_task_exact");
    assert_case_vm_int(
        "tensor_opt_const_shadow_read_before_let_declines_whole_task_exact", 1);
}

void
test_codegen_tensor_opt_const_shadow_read_before_let_absolute_untouched(void)
{
    /* The checker folds `x`'s own `g` reference into its literal value
     * (`5 + a`) -- the same unconditional const-fold every reference
     * to `g` gets, whether or not a macro is involved, and whether the
     * reference is before or after the shadow -- so the two occurrences
     * are no longer textually identical by the time this reaches
     * codegen; `y`'s `g` denotes the shadowing LOCAL, which is never a
     * const and so is never folded. `, a);` still matches BOTH
     * (`velo_lang_iadd(((int64_t)5), a);` and `velo_lang_iadd(g, a);`) and
     * appears exactly TWICE: `_topt_read_before_let` sees the hazard
     * SYNTACTICALLY, before any folding, and declines the whole task
     * unconditionally, so `x`/`y` are computed independently rather than one
     * reusing the other's value. */
    assert_opt_body_contains_count(
        "tensor_opt_const_shadow_read_before_let_declines_whole_task_exact",
        "\nvelo_user_const_shadow_read_before_let_opt(", ", a);", 2);
}

void
test_codegen_tensor_opt_self_init_shadow_macro_equivalence(void)
{
    assert_codegen_loaded_pure(
        "tensor_opt_self_init_shadow_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_self_init_shadow_declines_whole_task_exact",
                       1);
}

void
test_codegen_tensor_opt_self_init_shadow_absolute_untouched(void)
{
    /* As in the const-shadow pin above, `g`'s own const-fold (`5 + a`
     * on its right-hand side) and `y`'s read of the new LOCAL `g`
     * (never folded) are no longer textually identical by the time
     * this reaches codegen; `, a);` (the iadd's tail) matches both and appears
     * exactly TWICE, proving `_topt_read_before_let` declined the whole task
     * (the Let's own initializer read) rather than merging `g`'s
     * initializer with `y`. */
    assert_opt_body_contains_count(
        "tensor_opt_self_init_shadow_declines_whole_task_exact",
        "\nvelo_user_self_init_shadow_opt(", ", a);", 2);
}

/* gitea #355: pin the bug itself (not `@tensor_opt`'s own CSE logic) --
 * a zero-transform ECHO item macro, same shape as tests/lang_cases/
 * meta.velo's `macro_355_*` cases, each proving the sibling reifies and
 * returns the SAME value as the original on BOTH backends (VM via
 * assert_case_vm_int, native via assert_codegen_loaded_pure's compile-
 * and-run). */
void
test_codegen_macro_355_echo_param_reassign(void)
{
    assert_codegen_loaded_pure("macro_355_echo_param_reassign_both_backends");
    assert_case_vm_int("macro_355_echo_param_reassign_both_backends", 11);
}

void
test_codegen_macro_355_echo_ordinary_local(void)
{
    assert_codegen_loaded_pure("macro_355_echo_ordinary_local_both_backends");
    assert_case_vm_int("macro_355_echo_ordinary_local_both_backends", 2);
}

/* gitea #355 review follow-up (Blocker, fixed): a local that shares a
 * spelling with a top-level declaration INVISIBLE from the decorated
 * task's own module (here, `ast`'s public `block_to_source`, reachable
 * only because `tensoropt` transitively imports `ast`) must reify and
 * run exactly like the hand-written original -- requiring VISIBILITY in
 * `macro_item_binder_is_outer_name`'s exemption is what makes this true;
 * an earlier cut exempted ANY `find_top_decl` match and regressed this
 * exact shape (a program that compiled at 0f87405c). */
void
test_codegen_tensor_opt_local_shadows_invisible_top_decl(void)
{
    assert_codegen_loaded_pure(
        "tensor_opt_local_shadows_invisible_top_decl_exact");
    assert_case_vm_int("tensor_opt_local_shadows_invisible_top_decl_exact", 6);
}

/* gitea #365: a PARAMETER (task or lambda) and every local binder kind
 * spelled like an invisible top-level declaration must reify and run
 * exactly like the original -- the free-reference walk is scope-correct. */
void
test_codegen_macro_365_param_and_local_shadow_invisible_decls(void)
{
    assert_codegen_loaded_pure(
        "macro_365_param_and_local_shadow_invisible_decls_both_backends");
    assert_case_vm_int(
        "macro_365_param_and_local_shadow_invisible_decls_both_backends", 26);
}

/* gitea #438: the macro hygiene renamer respects inner binders. One case per
 * binder kind, each an ABSOLUTE value on the VM oracle plus the native
 * differential (assert_codegen_loaded_pure_value): the bug was a shared wrong
 * answer, which a differential alone cannot see. The item-tier cases encode
 * orig * 1000 (or 10000) + the `_opt` sibling, so a disagreement is a wrong
 * value too. */
void
test_codegen_macro_438_lambda_param_shadows_renamed_local(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_lambda_param_shadows_renamed_local", 16016);
}

void
test_codegen_macro_438_lambda_free_local_still_renamed(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_lambda_free_local_still_renamed", 40040);
}

void
test_codegen_macro_438_comprehension_var_iterable_reads_outer(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_comprehension_var_iterable_reads_outer", 26026);
}

void
test_codegen_macro_438_for_var_rebinds_local(void)
{
    assert_codegen_loaded_pure_value("macro_438_for_var_rebinds_local", 302302);
}

void
test_codegen_macro_458_parallel_for_result_survives_item_macro(void)
{
    assert_codegen_loaded_pure_value(
        "macro_458_parallel_for_result_survives_item_macro", 10100606);
}

void
test_codegen_macro_438_match_capture_rebinds_local(void)
{
    assert_codegen_loaded_pure_value("macro_438_match_capture_rebinds_local",
                                     1205204);
}

void
test_codegen_macro_438_select_case_rebinds_local(void)
{
    assert_codegen_loaded_pure_value("macro_438_select_case_rebinds_local",
                                     21212121);
}

void
test_codegen_macro_438_domain_name_is_not_a_value_binder(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_domain_name_is_not_a_value_binder", 41041);
}

void
test_codegen_macro_438_template_lambda_param_shadows_template_local(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_template_lambda_param_shadows_template_local", 7);
}

void
test_codegen_macro_438_template_lambda_param_spelled_like_macro_param(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_template_lambda_param_spelled_like_macro_param", 20);
}

void
test_codegen_macro_438_template_lambda_param_spelled_like_caller_local(void)
{
    assert_codegen_loaded_pure_value(
        "macro_438_template_lambda_param_spelled_like_caller_local", 13);
}

void
test_codegen_macro_438_template_for_var_rebinds_local(void)
{
    assert_codegen_loaded_pure_value("macro_438_template_for_var_rebinds_local",
                                     22);
}

void
test_codegen_tensor_opt_opaque_expr_macro_equivalence(void)
{
    assert_codegen_loaded_pure(
        "tensor_opt_opaque_ternary_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_opaque_ternary_declines_whole_task_exact",
                       1);
    assert_codegen_loaded_pure(
        "tensor_opt_opaque_comprehension_declines_whole_task_exact");
    assert_case_vm_int(
        "tensor_opt_opaque_comprehension_declines_whole_task_exact", 1);
    assert_codegen_loaded_pure(
        "tensor_opt_opaque_lambda_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_opaque_lambda_declines_whole_task_exact", 1);
    /* focused review N1: the gate's Assign / Return / ExprStmt arms. */
    assert_codegen_loaded_pure(
        "tensor_opt_opaque_in_assign_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_opaque_in_assign_declines_whole_task_exact",
                       1);
    assert_codegen_loaded_pure(
        "tensor_opt_opaque_in_return_declines_whole_task_exact");
    assert_case_vm_int("tensor_opt_opaque_in_return_declines_whole_task_exact",
                       1);
    assert_codegen_loaded_pure(
        "tensor_opt_opaque_in_exprstmt_declines_whole_task_exact");
    assert_case_vm_int(
        "tensor_opt_opaque_in_exprstmt_declines_whole_task_exact", 1);
}

void
test_codegen_tensor_opt_opaque_expr_absolute_untouched(void)
{
    /* In each variant `a * b` still appears TWICE (unmerged) in the
     * `_opt` sibling: an `Opaque` node (a ternary, a comprehension, a
     * lambda) buried INSIDE an admitted statement's own expression --
     * not merely at the statement's top level -- disqualifies the
     * WHOLE task (gitea #204 review finding D2; before the fix, hygiene
     * also could not see names read only inside such an expression). */
    assert_opt_body_contains_count(
        "tensor_opt_opaque_ternary_declines_whole_task_exact",
        "\nvelo_user_opaque_ternary_opt(", "velo_lang_imul(a, b)", 2);
    assert_opt_body_contains_count(
        "tensor_opt_opaque_comprehension_declines_whole_task_exact",
        "\nvelo_user_compr_case_opt(", "velo_lang_imul(a, b)", 2);
    assert_opt_body_contains_count(
        "tensor_opt_opaque_lambda_declines_whole_task_exact",
        "\nvelo_user_lambda_case_opt(", "velo_lang_imul(a, b)", 2);
    /* focused review N1: the Opaque node in an Assign value, a Return and
     * an ExprStmt, each AFTER the mergeable pair -- a gate that missed
     * that position would let the pair merge (count 1). */
    assert_opt_body_contains_count(
        "tensor_opt_opaque_in_assign_declines_whole_task_exact",
        "\nvelo_user_opaque_assign_opt(", "velo_lang_imul(a, b)", 2);
    assert_opt_body_contains_count(
        "tensor_opt_opaque_in_return_declines_whole_task_exact",
        "\nvelo_user_opaque_return_opt(", "velo_lang_imul(a, b)", 2);
    assert_opt_body_contains_count(
        "tensor_opt_opaque_in_exprstmt_declines_whole_task_exact",
        "\nvelo_user_opaque_exprstmt_opt(", "velo_lang_imul(a, b)", 2);
}
/* gitea #228 S1 — the scoped-pool MUST-NOT-REWIND corpus
 * (docs/scoped-pools-design.md §5.3): each program reads, after its loop or
 * on a later pass, a value the loop minted, so a rewind there would be a
 * use-after-free on both backends. The escape predicate's verdict for each
 * is pinned in test_lang_escape.c; here each is an ordinary parity case (and,
 * through codegen_parity_asan, an ASan run), which is what makes it a
 * permanent corpus once S2/S3 make the rewind live. */
/* gitea #228 S2: an ELIGIBLE loop's every exit edge, rewinding on the VM
 * (the ASan tier runs the VM half instrumented); both backends agree. */
static void
test_codegen_scope_rewind_vm_edges(void)
{
    assert_codegen_value("scope_rewind_vm_edges", 32);
}

static void
test_codegen_scope_rewind_declines_corpus(void)
{
    assert_codegen("scope_rewind_declines_append_read_after");
    assert_codegen("scope_rewind_carried_if_written");
    assert_codegen("scope_rewind_carried_last_binding");
    assert_codegen("scope_rewind_carried_split_element");
    assert_codegen("scope_rewind_declines_method_append");
    assert_codegen("scope_rewind_declines_dict_key");
    assert_codegen("scope_rewind_declines_scalar_append");
    assert_codegen("scope_rewind_carried_defer_before_loop");
    assert_codegen("scope_rewind_declines_shared_str_spawn");
    assert_codegen("scope_rewind_pending_child");
    assert_codegen("scope_rewind_declines_maybe_outer");
    /* gitea #1146: header ranges freed at exhaustion, every loop exit. */
    assert_codegen_out("scope_rewind_header_range_exits", "17 104670\n");
    assert_codegen_out("scope_rewind_header_range_leave_edges",
                       "2 23 4 3 11\n");
    /* gitea #968: words stored through two callee levels into outer values. */
    assert_codegen_out("scope_rewind_callee_word_stores",
                       "[37890, 2999] [1000, 1000, 1000] rec\n");
    /* gitea #1062: an outer receiver's method, a protocol dispatch through
     * a recursive satisfier, a covered recursive callee, `len` of a channel
     * of structs: each pass reclaimed. */
    assert_codegen_out("scope_rewind_outer_receiver_words", "31890 tg\n");
    assert_codegen_out("scope_rewind_protocol_dispatch", "60570\n");
    assert_codegen_out("scope_rewind_recursive_callee", "14000\n");
    assert_codegen_out("scope_rewind_chan_len", "13890 a\n");
    /* gitea #1062: CARRIED bindings over every edge, a bytes one, one in a
     * task that parks in its loop; DEEP mode's private interiors. */
    assert_codegen_out("scope_rewind_carried_edges",
                       "10010 3347 31 ;c6;c0;c1;c2;c3;c4;c5;c6;c0;c1;\n");
    assert_codegen_out("scope_rewind_carried_bytes", "6732 8 50\n");
    assert_codegen_out("scope_rewind_carried_async", "2000000\n");
    /* gitea #1515: a char read out of a str is a pass's own string. */
    assert_codegen_out("scope_rewind_carried_str_index",
                       "3 c=c q=\" r= eq=False\n4 c=d q=\" r= eq=False\n"
                       "5 c=e q=\" r=e eq=False\n6 c=f q=\" r=e eq=False\n"
                       "7 c=g q=\" r=e eq=False\n8 c=h q=\" r=e eq=False\n"
                       "\" e\n");
    assert_codegen_out("scope_rewind_carried_str_index_shapes",
                       "0 a \n1 b \n3 d c\n4 e c\nb d c\n");
    assert_codegen_out("scope_rewind_carried_shared_list_index",
                       "6 c=w6xyz q=w2xyz\n7 c=w7xyz q=w2xyz\nw2xyz\n");
    assert_codegen_out("scope_rewind_deep_fields", "22890\n");
    assert_codegen_out("scope_rewind_declines_deep_reach", "2000 2001 p1 p1\n");
    /* gitea #1160: CALL scopes, a return in every block context. */
    assert_codegen_out("scope_rewind_call_returns",
                       "note0\nnote100\nnote200\nnote300\n"
                       "584 3782 59498 -1 398 4 v0 one\n");
    assert_codegen_out("scope_rewind_call_recursive", "1 62550 59\n");
}

/* gitea #1206: self tail calls run as a loop on both backends, each at a
 * depth past a native C stack and the VM's call-depth limit (one parks every
 * round); a fault inside the loop names the user's `return`. */
static void
test_codegen_self_tail_calls(void)
{
    assert_codegen_out("tail_call_accumulate", "500000500000\n");
    assert_codegen_out("tail_call_static_method", "500000500000\n");
    assert_codegen_out("tail_call_rebind_order", "21 12 21\n");
    assert_codegen_out("tail_call_defaults_and_keywords", "2000000 8\n");
    assert_codegen_out("tail_call_in_loop_and_match", "699993 ddd\nstop 2 d\n");
    assert_codegen_out("tail_call_falls_through", "800000\n400000\ndone\n");
    assert_codegen_out("tail_call_builds_str", "5000 1000 2 098765432109\n");
    assert_codegen_out("tail_call_parking", "4999950000\n");
    /* Arguments evaluate as written; shapes left as calls. */
    assert_codegen_out("tail_call_keyword_order", "b\nn\nb\nn\n72\n");
    assert_codegen_out("tail_call_default_names_left_alone", "500\n");
    assert_codegen_out("tail_call_macro_left_alone",
                       "leave 0\nleave 1\nleave 2\nleave 3\n6\n");
    assert_codegen_out("tail_call_meta_if_left_alone", "4501500\n");
    assert_fault_position("tail_call_fault",
                          "return walk(n - 1, acc + 100 // (n - 3))");
    /* A str parameter lives in a local the loop appends to in place. */
    assert_codegen_out("tail_call_str_param_appends", "100 ***\n");
    assert_codegen_out("tail_call_str_param_rebound", "abababababab 11994\n");
}

/* gitea #1210: recursion over `xs[k:]` reads by offset on both backends; the
 * deep case is one loop; the shapes left as written keep their answers. */
static void
test_codegen_slice_recursion(void)
{
    assert_codegen_out("slice_rec_list_tail", "2999997\n");
    assert_codegen_out("slice_rec_str_not_tail", "3 667\n");
    assert_codegen_out("slice_rec_steps_and_bounds", "14 5\n2\n18\n");
    assert_codegen_out("slice_rec_left_alone", "6 6 1 14\n");
    assert_codegen_out("slice_rec_own_len", "3\n");
    assert_codegen_out("slice_rec_huge_start", "1\n");
    /* Routes by which the caller's list changes, or is read, after the slice
     * was made: each left as written, so each round reads its copy. */
    assert_codegen_out("slice_rec_lambda_escape", "4\n4\n");
    assert_codegen_out("slice_rec_mutating_callback",
                       "10204\n10207\n[1, 2, 9]\n");
    assert_codegen_out("slice_rec_pure_callback", "5999994\n");
    assert_codegen_out("slice_rec_static_method", "2999997\n");
    assert_fault_position("slice_rec_fault",
                          "return pairs(xs[2:], n + xs[0] * xs[1])");
}

/* gitea #1211: `return p + f(...)` over `str` carries the prefix on both
 * backends: the deep cases are one loop, the prefix runs before the call's
 * arguments, and the shapes left as written keep their answers. */
static void
test_codegen_accumulator_recursion(void)
{
    assert_codegen_out("acc_rec_deep", "xxxxxxxxxx.\n");
    assert_codegen_out("acc_rec_static_method", "xxxxxxxxxx.\n");
    assert_codegen_out("acc_rec_order", "eval p2\neval a2\neval p1\neval a1\n"
                                        "eval end\np2p1end\n");
    assert_codegen_out("acc_rec_shapes", "54321 3999 0,1,2,3,4\n");
    assert_codegen_out("acc_rec_locals", "750001 <e0<9<e8<\n");
    assert_codegen_out("acc_rec_left_alone", "12345 55 16\n");
    assert_codegen_out("acc_rec_struct_prefix", "<3><2><1>.\n");
    assert_codegen_out("acc_rec_shadowed_param", "<k><k><k>.\n");
    assert_codegen_out("acc_rec_contexts_left_alone", "defer .\nddd. ll.\n");
    assert_fault_position("acc_rec_fault",
                          "return str(10 // (n - 3)) + f(n - 1)");
}

/* gitea #228 S1 — the copy classes the scope predicate's spawn/send sinks
 * trust (velo_lang_cross_class_of says COPIED on both backends), OBSERVED:
 * each case mutates one side after the crossing, and the other side must
 * not see it. test_lang_escape.c pins the table rows; these pin that the
 * backends actually do what the rows say. */
static void
test_codegen_scope_copy_class_observed(void)
{
    assert_codegen("scope_copy_class_spawn_list");
    assert_codegen("scope_copy_class_spawn_struct");
    assert_codegen("scope_copy_class_spawn_dict");
    assert_codegen("scope_copy_class_spawn_set");
    assert_codegen("scope_copy_class_send_list");
}

/* gitea #228 S3 — the NATIVE loop-iteration scope
 * (docs/scoped-pools-design.md §2.2). The `scope_rewind_native_*` cases are
 * eligible on every loop the predicate admits, so each runs as a parity case
 * (and, through codegen_parity_asan, instrumented — a rewound arena range is
 * poisoned); the emission pins below then read the generated C with every
 * space and newline squashed out (scope_case_text), so they pin ORDER
 * (defers -> rewinds -> jump, innermost level first) without pinning
 * indentation. */
static int
count_substr(const char *text, const char *needle)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, needle)) != NULL; p++) {
        n++;
    }
    return n;
}

/* Every occurrence of @p jump in @p text[from, to) must be IMMEDIATELY
 * preceded (squashed text, so "immediately" is exact) by a rewind statement
 * `<rewind><digits>);` — @p rewind is the call up to the mark's number. */
static void
assert_each_jump_rewinds(const char *text, const char *from, const char *to,
                         const char *jump, const char *rewind, const char *msg)
{
    size_t rl = strlen(rewind);
    int seen = 0;
    for (const char *p = from; (p = strstr(p, jump)) != NULL && p < to; p++) {
        seen++;
        const char *q = p;
        bool ok = (size_t)(q - text) >= 2 && q[-1] == ';' && q[-2] == ')';
        q -= 2;
        while (ok && q > text && q[-1] >= '0' && q[-1] <= '9') {
            q--;
        }
        ok = ok && (size_t)(q - text) >= rl && strncmp(q - rl, rewind, rl) == 0;
        TEST_ASSERT_TRUE_MESSAGE(ok, msg);
    }
    TEST_ASSERT_TRUE_MESSAGE(seen > 0, msg);
}

static void
test_codegen_scope_rewind_native_parity(void)
{
    assert_codegen("scope_rewind_native_sync_edges");
    assert_codegen("scope_rewind_native_async_edges");
    assert_codegen("scope_rewind_native_select_loser");
    assert_codegen("scope_rewind_native_contexts");
    assert_codegen("scope_rewind_native_lazy_instance");
    assert_codegen("scope_rewind_native_no_mint");
}

static void
test_codegen_scope_rewind_native_emission(void)
{
    /* SYNC: C-local marks, taken once before each C loop (the inner `for`'s
     * AFTER its iterable list is built); a raw `continue;`/`break;` owes its
     * own rewind; a multi-level `break outer` rewinds inner THEN outer before
     * its goto; a multi-level `continue outer` rewinds only the inner level
     * and lands on the `cont` label that precedes the outer's tail rewind. */
    char *t = scope_case_text("scope_rewind_native_sync_edges");
    const char *m0 = strstr(t, "velo_arena_mark_tvelo__amark0="
                               "velo_arena_mark(velo__arena);"
                               "velo_arena_mark_tvelo__amark0_cf=velo__amark0;"
                               "(void)velo__amark0_cf;while(");
    TEST_ASSERT_NOT_NULL_MESSAGE(m0, "the outer loop's mark precedes it");
    const char *lst = strstr(t, "velo_list_i64*w___I___lst=");
    const char *m1 = strstr(t, "velo_arena_mark_tvelo__amark1=");
    TEST_ASSERT_TRUE_MESSAGE(lst != NULL && m1 != NULL && lst < m1,
                             "the inner mark is taken AFTER its iterable");
    const char *end = strstr(t, "velo__loop0_brk:;");
    TEST_ASSERT_NOT_NULL(end);
    assert_each_jump_rewinds(t, m0, end, "continue;",
                             "velo_arena_rewind(velo__arena,velo__amark",
                             "every raw continue; rewinds first");
    assert_each_jump_rewinds(t, m0, end, "break;",
                             "velo_arena_rewind(velo__arena,velo__amark",
                             "every raw break; rewinds first");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo_arena_rewind(velo__arena,velo__amark1);"
                  "velo_arena_rewind(velo__arena,velo__amark0);"
                  "gotovelo__loop0_brk;"),
        "break outer: inner rewind, then outer, then the goto");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo_arena_rewind(velo__arena,velo__amark1);"
                  "gotovelo__loop0_cont;"),
        "continue outer: the inner level's rewind before the goto");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0,
        count_substr(t, "velo_arena_rewind(velo__arena,velo__amark0);"
                        "gotovelo__loop0_cont;"),
        "continue outer must not rewind the outer level twice");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo__loop0_cont:;"
                  "velo_arena_rewind(velo__arena,velo__amark0);}"),
        "the outer tail rewind sits after the cont label");
    /* The DEFER runs before the rewind on the `continue` edge (§2.2): the
     * defer body's read of `s` lies between the `if` and the rewind. */
    const char *ifc = strstr(m0, "if(i==((int64_t)2)){");
    const char *rc = strstr(m0, "velo_arena_rewind(velo__arena,velo__amark0);"
                                "continue;");
    TEST_ASSERT_TRUE_MESSAGE(ifc != NULL && rc != NULL && ifc < rc, "shape");
    const char *def = strstr(ifc, "(s)->velo__len");
    TEST_ASSERT_TRUE_MESSAGE(def != NULL && def < rc,
                             "the pass's defer runs BEFORE its rewind");
    free(t);

    /* ASYNC: persisted marks, taken once before the top label; the pass ends
     * at `_cont` (arena, regions, future pool); a `break` rewinds first. */
    t = scope_case_text("scope_rewind_native_async_edges");
    TEST_ASSERT_NOT_NULL(strstr(t, "velo_arena_mark_tvelo__scope0_amark;"
                                   "velo_arena_mark_tvelo__scope0_amark_cf;"
                                   "size_tvelo__scope0_fmark;"
                                   "size_tvelo__scope0_rmark;"));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo__t->velo__scope0_amark=velo_arena_mark(velo__arena);"
                  "velo__t->velo__scope0_amark_cf=velo__t->velo__scope0_amark;"
                  "velo__t->velo__scope0_fmark=velo__t->velo__futures.count;"
                  "velo__t->velo__scope0_rmark=velo_lang_region_pool_mark("),
        "the async marks are taken once, into the task struct");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo__main_loop0_cont:"
                  "velo_arena_rewind(velo__arena,velo__t->velo__scope0_amark);"
                  "velo_lang_region_pool_rewind(velo__regions,"
                  "velo__t->velo__scope0_rmark);"
                  "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
                  "velo__t->velo__scope0_fmark);"),
        "the pass ends at the cont label, before the advance");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        2,
        count_substr(t, "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
                        "velo__t->velo__scope0_fmark);"
                        "gotovelo__main_loop0_done;"),
        "both breaks out of the outer loop rewind before the goto");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
                  "velo__t->velo__scope1_fmark);gotovelo__main_loop"),
        "the inner parking loop's break rewinds it");
    free(t);

    /* SELECT: the loser's cell is pending at the rewind and KEPT; a later
     * pass's rewind releases it once settled. */
    t = scope_case_text("scope_rewind_native_select_loser");
    TEST_ASSERT_NOT_NULL(
        strstr(t, "velo_lang_future_pool_rewind(&velo__t->velo__futures,"
                  "velo__t->velo__scope0_fmark);"));
    free(t);

    /* Every sync block context: a method, a helper, two match arms, a loop
     * in an else branch and the loop nested in it — six marks. */
    t = scope_case_text("scope_rewind_native_contexts");
    TEST_ASSERT_EQUAL_INT(6, count_substr(t, "_cf=velo__amark")); /* + floor */
    free(t);

    /* The same-level NAMED `break outer` (a raw `break;`) runs the pass's
     * defer before its rewind too. */
    t = scope_case_text("scope_rewind_native_sync_edges");
    const char *if5 = strstr(t, "if(i==((int64_t)5)){");
    const char *rb5 = if5 != NULL ? strstr(if5, "velo_arena_rewind(velo__arena,"
                                                "velo__amark0);break;")
                                  : NULL;
    const char *d5 = if5 != NULL ? strstr(if5, "(s)->velo__len") : NULL;
    TEST_ASSERT_TRUE_MESSAGE(rb5 != NULL && d5 != NULL && d5 < rb5,
                             "named same-level break: defer, rewind, break");
    free(t);

    /* CALL scopes (gitea #1160): every eligible function that mints marks
     * once at entry (label, pick, scan, arm, keep, raw, inner, outer,
     * note); every one that returns a str or bytes copies it out (pick's
     * three returns, arm's three, keep's two, label, raw, inner); note's
     * value-less return and its fall-off end, outer's return and scan's three
     * rewind with nothing to copy, as do the unreachable fall-off ends of
     * pick and arm (an if / match the C compiler cannot see is total);
     * main (the entry task) marks nothing. scan keeps long-lived stores in
     * a per-call region (MM v3 W1): its three rewinds adopt it first, so
     * the rewind frees it with the rest of the call. */
    t = scope_case_text("scope_rewind_call_returns");
    TEST_ASSERT_EQUAL_INT(
        9, count_substr(t, "velo_arena_mark_tvelo__cmark=velo_arena_mark("));
    TEST_ASSERT_EQUAL_INT(11, count_substr(t, "velo_cgstr_carry_out(velo__"));
    TEST_ASSERT_EQUAL_INT(
        5, count_substr(t, "{velo_arena_rewind(velo__arena,velo__cmark);}"));
    TEST_ASSERT_EQUAL_INT(
        3, count_substr(t, "{velo_arena_adopt(velo__arena,velo__ll);"
                           "velo_arena_rewind(velo__arena,velo__cmark);}"));
    free(t);

    /* An eligible loop that provably mints nothing gets no mark at all. */
    t = scope_case_text("scope_rewind_native_no_mint");
    TEST_ASSERT_NULL_MESSAGE(strstr(t, "velo_arena_mark("),
                             "a mint-free pass must not pay a rewind");
    free(t);

    /* A lazy generator `for` is not an iteration scope (S4 makes it an
     * INSTANCE scope, so it marks too): the `while` around it marks its
     * pass and the instance marks itself, right before its state struct. */
    t = scope_case_text("scope_rewind_native_lazy_instance");
    TEST_ASSERT_EQUAL_INT(2, count_substr(t, "velo_arena_mark("));
    TEST_ASSERT_EQUAL_INT(
        1, count_substr(
               t, "_cf;velo_gen_words___I___t")); /* the mark, its floor */
    free(t);

    /* A CARRIED binding (gitea #1062): one carrying rewind, above the
     * loop's carry floor (gitea #1798), which the mark sets. */
    t = scope_case_text("scope_rewind_carried_if_written");
    TEST_ASSERT_EQUAL_INT(1, count_substr(t, "velo_cgstr_carry_rewind("));
    TEST_ASSERT_EQUAL_INT(
        1, count_substr(t, "velo_cgstr_carry_rewind(velo__arena,&velo__amark"));
    TEST_ASSERT_EQUAL_INT(1, count_substr(t, "_cf=velo__amark"));
    free(t);

    /* DECLINED loops emit nothing — no mark, no rewind, no field. */
    static const char *const declined[] = {
        "scope_rewind_declines_shared_str_spawn",
    };
    for (size_t i = 0; i < sizeof declined / sizeof declined[0]; i++) {
        t = scope_case_text(declined[i]);
        TEST_ASSERT_NULL_MESSAGE(strstr(t, "velo_arena_mark("), declined[i]);
        TEST_ASSERT_NULL_MESSAGE(strstr(t, "_fmark"), declined[i]);
        free(t);
    }
}

static void
test_codegen_scope_rewind_instance_parity(void)
{
    /* gitea #228 S4: the generator-INSTANCE scope's eligible shapes and its
     * must-not-rewind corpus, compiled, run and diffed against the VM
     * (codegen_parity_asan runs every one of them instrumented). */
    assert_codegen("scope_rewind_instance_edges");
    assert_codegen("scope_rewind_instance_stateful");
    assert_codegen("scope_rewind_instance_return");
    assert_codegen("scope_rewind_instance_nested");
    assert_codegen("scope_rewind_instance_label_edges");
    assert_codegen("scope_rewind_instance_carry_retained_yield");
    assert_codegen("scope_rewind_instance_carry_abandoned");
    assert_codegen("scope_rewind_instance_carry_nested");
    assert_codegen("scope_rewind_instance_declines_outer_append");
    assert_codegen("scope_rewind_instance_declines_outer_method");
    assert_codegen("scope_rewind_instance_fallible");
    assert_codegen("scope_rewind_instance_fallible_labels");
    assert_codegen("scope_rewind_instance_fallible_async");
    assert_codegen("scope_rewind_instance_declines_propagate_body");
    assert_codegen("scope_rewind_instance_declines_fallible_nested");
    /* The two native residues S3 left, lifted in S4. */
    assert_codegen("scope_rewind_native_gen_body");
    assert_codegen("scope_rewind_declines_gen_yield_loop");
    /* gitea #1232 step 1: a generator's loop carries, never across a yield. */
    assert_codegen("scope_rewind_carried_gen_loop");
    assert_codegen("scope_rewind_declines_gen_yield_carry");
    assert_codegen("scope_rewind_instance_declines_carry_accumulator");
    assert_codegen("scope_rewind_native_recv_loop");
}

static void
test_codegen_scope_rewind_residue_emission(void)
{
    /* gitea #228 S4, the RECV LOOP: main's struct persists the mark (as does
     * producer's, for its own send loop), taken once BEFORE the pre-guard
     * (the resume label doubles as the back-edge target, so a mark after it
     * would be retaken every pass); the pass ends after the tail's defer and
     * right before the back edge. */
    char *t = scope_case_text("scope_rewind_native_recv_loop");
    TEST_ASSERT_EQUAL_INT(2, count_substr(t, "velo_arena_mark_t"
                                             "velo__scope0_amark;"));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo__t->velo__scope0_amark=velo_arena_mark(velo__arena);"
                  "velo__t->velo__scope0_amark_cf=velo__t->velo__scope0_amark;"
                  "if(!(*velo__err==VELO_SUCCESS&&(got<((int64_t)20)))){"),
        "the recv loop's mark precedes its pre-guard");
    const char *rw = strstr(
        t,
        "velo_arena_rewind(velo__arena,velo__t->velo__scope0_amark);"
        "if(*velo__err==VELO_SUCCESS&&(got<((int64_t)20))){gotovelo__main_s");
    TEST_ASSERT_NOT_NULL_MESSAGE(rw, "the rewind sits right before the back "
                                     "edge");
    const char *lbl = strstr(t, "_label:;");
    const char *def = lbl != NULL ? strstr(lbl, "((s)->velo__len)") : NULL;
    TEST_ASSERT_TRUE_MESSAGE(def != NULL && def < rw,
                             "the tail's defer runs BEFORE the rewind");
    free(t);

    /* LOOPS IN A GENERATOR BODY: the yield-free `while` and the yield-free
     * lazy pull (an instance) rewind in BOTH lowerings of the generator — the
     * step machine and the eager collector — and main's instance marks
     * once; the yielding `while` marks nothing. */
    t = scope_case_text("scope_rewind_native_gen_body");
    TEST_ASSERT_EQUAL_INT(5, count_substr(t, "velo_arena_mark(velo__arena);"));
    const char *step =
        strstr(t, "velo_gen_words___I___step(velo_gen_words___I___t*velo__g,");
    TEST_ASSERT_NOT_NULL(step);
    const char *eager =
        strstr(step, "velo_user_words(velo_arena_t*velo__arena");
    TEST_ASSERT_NOT_NULL(eager);
    const char *sm = strstr(step, "velo_arena_mark(velo__arena);");
    TEST_ASSERT_TRUE_MESSAGE(sm != NULL && sm < eager,
                             "the step machine's own loop marks");
    free(t);
    /* The generator's yielding loop marks in NEITHER lowering (main's own
     * print loop over the collected list may mark; that is main's). */
    t = scope_case_text("scope_rewind_declines_gen_yield_loop");
    const char *mrun =
        strstr(t, "velo_user_main___I___run(velo_task_header_t*velo__self)");
    const char *gm = strstr(t, "velo_arena_mark(");
    TEST_ASSERT_NOT_NULL(mrun);
    TEST_ASSERT_TRUE_MESSAGE(gm == NULL || gm > mrun,
                             "a loop whose pass yields never marks");
    free(t);
}

static void
test_codegen_scope_rewind_instance_emission(void)
{
    /* gitea #228 S4 (docs/scoped-pools-design.md §2.3): the instance's mark
     * is the first statement of its block — BEFORE its state struct and
     * its arguments; its END (after the C loop closes, where exhaustion and
     * a raw `break;` land) holds the one rewind; `continue outer` and
     * `break outer` leave the instance and rewind it before their gotos
     * (after the defer reading the yielded value); a raw `break;` or
     * `continue;` of the lazy loop itself carries NO rewind — the first
     * lands on the end rewind, the second stays in the instance. */
    char *t = scope_case_text("scope_rewind_instance_edges");
    const char *m0 = strstr(t, "velo_arena_mark_tvelo__amark0="
                               "velo_arena_mark(velo__arena);"
                               "velo_arena_mark_tvelo__amark0_cf=velo__amark0;"
                               "(void)velo__amark0_cf;"
                               "velo_gen_words___I___tvelo__gsi");
    TEST_ASSERT_NOT_NULL_MESSAGE(m0, "the mark opens the instance block");
    const char *fill = strstr(m0, ".n=i;");
    TEST_ASSERT_NOT_NULL_MESSAGE(fill, "the argument is filled after it");
    TEST_ASSERT_EQUAL_INT(1, count_substr(t, "velo_arena_mark("));
    const char *endr =
        strstr(t, "}velo_arena_rewind(velo__arena,velo__amark0);}");
    TEST_ASSERT_TRUE_MESSAGE(endr != NULL && endr > fill,
                             "the instance's end rewind follows its C loop");
    const char *co = strstr(t, "velo_arena_rewind(velo__arena,velo__amark0);"
                               "gotovelo__loop0_cont;");
    const char *bo = strstr(t, "velo_arena_rewind(velo__arena,velo__amark0);"
                               "gotovelo__loop0_brk;");
    TEST_ASSERT_NOT_NULL_MESSAGE(co, "continue outer rewinds the instance");
    TEST_ASSERT_NOT_NULL_MESSAGE(bo, "break outer rewinds the instance");
    /* The defer (total + len(w)) runs between the `if` and the rewind. */
    const char *if7 = strstr(m0, "if(i==((int64_t)7)){");
    TEST_ASSERT_TRUE_MESSAGE(if7 != NULL && if7 < bo, "shape");
    const char *d7 = strstr(if7, "((w)->velo__len)");
    TEST_ASSERT_TRUE_MESSAGE(d7 != NULL && d7 < bo,
                             "the defer runs BEFORE the instance's rewind");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, count_substr(t, "velo__amark0);break;"),
        "a raw break; of the lazy loop lands on the end rewind");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, count_substr(t, "velo__amark0);continue;"),
        "a continue of the lazy loop stays in the instance");
    TEST_ASSERT_EQUAL_INT(3, count_substr(t, "velo__amark0);"));
    free(t);

    /* Labelled edges that TARGET the lazy loop from a nested loop: `break
     * lz` leaves the inner pass (amark1) and the instance (amark0) before its
     * goto past the instance block; `continue lz` leaves only the inner pass
     * — rewinding the instance there would free the stateful generator's
     * live `prefix` (a silent wrong answer natively: the reclaimed bytes are
     * re-allocated before they are read, so ASan cannot see it). */
    t = scope_case_text("scope_rewind_instance_label_edges");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo_arena_rewind(velo__arena,velo__amark1);"
                  "velo_arena_rewind(velo__arena,velo__amark0);"
                  "gotovelo__loop0_brk;"),
        "break scope: the inner pass, then the instance, then the goto");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo_arena_rewind(velo__arena,velo__amark1);"
                  "gotovelo__loop0_cont;"),
        "continue scope: the inner pass's rewind before the goto");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, count_substr(t, "velo__amark0);gotovelo__loop0_cont;"),
        "continue scope must not rewind the instance it stays in");
    free(t);

    /* Nested eligible instances: two marks, each opening its own block. */
    t = scope_case_text("scope_rewind_instance_nested");
    TEST_ASSERT_EQUAL_INT(
        2, count_substr(t, "_cf;velo_gen_words___I___t")); /* mark, floor */
    free(t);

    /* A `return` out of an instance (three levels deep) rewinds nothing. */
    t = scope_case_text("scope_rewind_instance_return");
    /* The returned value now lands in a site-checking temp before the C
     * `return` (gitea #387), so the value computation is anchored there. */
    const char *ret = strstr(t, "velo__rret=(velo__aseq");
    TEST_ASSERT_TRUE(ret != NULL && ret - t > 96);
    char before[97];
    memcpy(before, ret - 96, 96);
    before[96] = '\0';
    TEST_ASSERT_NULL_MESSAGE(strstr(before, "velo_arena_rewind"),
                             "no rewind on the return edge");
    free(t);

    /* DECLINED instances: no mark opens the instance block (any other mark
     * in these programs belongs to an ordinary iteration scope). */
    static const char *const declined[] = {
        "scope_rewind_instance_declines_carry_accumulator",
        "scope_rewind_instance_declines_outer_append",
        "scope_rewind_instance_declines_outer_method",
        "scope_rewind_instance_declines_propagate_body",
    };
    for (size_t i = 0; i < sizeof declined / sizeof declined[0]; i++) {
        t = scope_case_text(declined[i]);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, count_substr(t, "_cf;velo_gen_"),
                                      declined[i]);
        free(t);
    }

    /* A fallible pull's instance: the mark opens its block, and the one end
     * rewind sits AFTER the propagate path, so the failed exit skips it. */
    t = scope_case_text("scope_rewind_instance_fallible");
    TEST_ASSERT_EQUAL_INT(1, count_substr(t, "_cf;velo_gen_"));
    const char *prop = strstr(t, "if(velo__gerr");
    TEST_ASSERT_NOT_NULL(prop);
    const char *end_rewind = strstr(t, "velo_arena_rewind(velo__arena,");
    TEST_ASSERT_NOT_NULL(end_rewind);
    TEST_ASSERT_TRUE_MESSAGE(end_rewind > prop,
                             "the failed exit leaves before the rewind");
    free(t);

    /* The async lowering's order: past the loop, the failed test first. */
    t = scope_case_text("scope_rewind_instance_fallible_async");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(t, "velo__consume_loop0_done:;if(velo__t->velo__for0_gerr."),
        "the async failed exit leaves before the rewind");
    free(t);
}

/* The `signals` module's channels, Ctrl-C's and SIGTERM's, taken, parked on
 * and released in every block context
 * (tests/lang_cases/codegen/46_signals.velo). The signal itself is
 * tools/stop_signals.sh's. */
void
test_codegen_signals_every_block_context(void)
{
    assert_codegen_loaded_pure_out("sig_ctx_if", "11\n");
    assert_codegen_loaded_pure_out("sig_ctx_while", "21\n");
    assert_codegen_loaded_pure_out("sig_ctx_for", "3\n");
    assert_codegen_loaded_pure_out("sig_ctx_method", "13\n");
    assert_codegen_loaded_pure_out("sig_ctx_match", "14\n");
    assert_codegen_loaded_pure_out("sig_ctx_select", "15\n");
    assert_codegen_loaded_pure_out("sig_ctx_domain", "16\n");
    assert_codegen_loaded_pure_out("sig_ctx_error_match", "17\n");
    assert_codegen_loaded_pure_out("sig_ctx_file_with", "18\n");
    (void)remove("velo_cg_sig_ctx.tmp"); /* the case writes it into the cwd */
    assert_codegen_loaded_pure_out("sig_ctx_defer", "19\n");
    assert_codegen_loaded_pure_out("sig_catch_answers",
                                   "False\nFalse\nFalse\n15 2\n10\n");
}

#endif /* VELO_CG_RUNS: the datasets.velo cases */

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
    RUN_TEST(test_emit_module_gate);
    RUN_TEST(test_emit_module_emits_a_manifest);
    RUN_TEST(test_emit_module_copies_the_argument_line);
    RUN_TEST(test_emit_module_tokenizes_the_argument_line);
    RUN_TEST(test_codegen_scope_rewind_declines_corpus);
    RUN_TEST(test_codegen_scope_rewind_vm_edges);
    RUN_TEST(test_codegen_scope_rewind_native_parity);
    RUN_TEST(test_codegen_scope_rewind_native_emission);
    RUN_TEST(test_codegen_scope_rewind_instance_parity);
    RUN_TEST(test_codegen_scope_rewind_instance_emission);
    RUN_TEST(test_codegen_scope_rewind_residue_emission);
    RUN_TEST(test_codegen_self_tail_calls);
    RUN_TEST(test_codegen_slice_recursion);
    RUN_TEST(test_codegen_accumulator_recursion);
    RUN_TEST(test_codegen_scope_copy_class_observed);
    RUN_TEST(test_emit_lib_gate);
    RUN_TEST(test_emit_lib_emits_a_header_and_a_unit);
    RUN_TEST(test_emit_lib_str_exports_take_the_result_arena);
    RUN_TEST(test_emit_lib_infallible_str_exports_confine_the_latch);
    RUN_TEST(test_emit_lib_struct_exports_mirror_the_declaration);
    RUN_TEST(test_emit_lib_imported_struct_mirrors_carry_the_module);
    RUN_TEST(test_emit_lib_list_exports_mirror_the_element);
    RUN_TEST(test_emit_lib_sum_exports_mirror_the_variants);
    RUN_TEST(test_emit_lib_rejects_an_abi_prefix_equal_to_the_stem);
    RUN_TEST(test_emit_lib_rejects_an_imported_collision_in_the_main_file);
    RUN_TEST(test_codegen_model_round_trip);
    RUN_TEST(test_codegen_model_round_trip_dtypes);
    RUN_TEST(test_codegen_model_empty_vocab);
    RUN_TEST(test_codegen_model_error_classes);
    RUN_TEST(test_codegen_model_round_trip_1000x64);
    RUN_TEST(test_codegen_model_extent_validation);
    RUN_TEST(test_codegen_model_round_trip_crlf);
    RUN_TEST(test_codegen_model_round_trip_special_values);
    RUN_TEST(test_codegen_datasets_vectorize_counts);
    RUN_TEST(test_codegen_datasets_split_deterministic);
    RUN_TEST(test_codegen_datasets_read_delimited_basic);
    RUN_TEST(test_codegen_datasets_read_delimited_crlf);
    RUN_TEST(test_codegen_datasets_read_delimited_ragged_row);
    RUN_TEST(test_codegen_datasets_read_delimited_ragged_row_no_header);
    RUN_TEST(test_codegen_datasets_tokenize_utf8_bytewise);
    RUN_TEST(test_codegen_datasets_read_delimited_missing_file);
    RUN_TEST(test_codegen_datasets_tokenize_edges);
    RUN_TEST(test_codegen_datasets_encode_labels);
    RUN_TEST(test_codegen_datasets_split_test_frac_empties_a_side);
    RUN_TEST(test_codegen_datasets_pipeline_end_to_end);
    RUN_TEST(test_codegen_classifier_logistic_step_exact);
    RUN_TEST(test_codegen_classifier_section14_cross_oracle);
    RUN_TEST(test_codegen_grad_const_call_sweep);
    RUN_TEST(test_codegen_classifier_literal_scalar_cross_oracle);
    RUN_TEST(test_codegen_grad_literal_scalar_sweep);
    RUN_TEST(test_codegen_tensor_opt_macro_equivalence);
    RUN_TEST(test_codegen_tensor_opt_cse_absolute_one_kernel);
    RUN_TEST(test_codegen_tensor_opt_impure_not_merged_absolute);
    RUN_TEST(test_codegen_tensor_opt_untyped_result_absolute_untouched);
    RUN_TEST(test_codegen_tensor_opt_control_flow_absolute_untouched);
    RUN_TEST(test_codegen_tensor_opt_hygienic_name_absolute);
    RUN_TEST(test_codegen_tensor_opt_param_shadow_macro_equivalence);
    RUN_TEST(test_codegen_tensor_opt_param_shadow_absolute_untouched);
    RUN_TEST(
        test_codegen_tensor_opt_const_shadow_read_before_let_macro_equivalence);
    RUN_TEST(
        test_codegen_tensor_opt_const_shadow_read_before_let_absolute_untouched);
    RUN_TEST(test_codegen_tensor_opt_self_init_shadow_macro_equivalence);
    RUN_TEST(test_codegen_tensor_opt_self_init_shadow_absolute_untouched);
    RUN_TEST(test_codegen_macro_355_echo_param_reassign);
    RUN_TEST(test_codegen_macro_355_echo_ordinary_local);
    RUN_TEST(test_codegen_tensor_opt_local_shadows_invisible_top_decl);
    RUN_TEST(test_codegen_macro_365_param_and_local_shadow_invisible_decls);
    RUN_TEST(test_codegen_macro_438_lambda_param_shadows_renamed_local);
    RUN_TEST(test_codegen_macro_438_lambda_free_local_still_renamed);
    RUN_TEST(test_codegen_macro_438_comprehension_var_iterable_reads_outer);
    RUN_TEST(test_codegen_macro_438_for_var_rebinds_local);
    RUN_TEST(test_codegen_macro_458_parallel_for_result_survives_item_macro);
    RUN_TEST(test_codegen_macro_438_match_capture_rebinds_local);
    RUN_TEST(test_codegen_macro_438_select_case_rebinds_local);
    RUN_TEST(test_codegen_macro_438_domain_name_is_not_a_value_binder);
    RUN_TEST(
        test_codegen_macro_438_template_lambda_param_shadows_template_local);
    RUN_TEST(
        test_codegen_macro_438_template_lambda_param_spelled_like_macro_param);
    RUN_TEST(
        test_codegen_macro_438_template_lambda_param_spelled_like_caller_local);
    RUN_TEST(test_codegen_macro_438_template_for_var_rebinds_local);
    RUN_TEST(test_codegen_tensor_opt_opaque_expr_macro_equivalence);
    RUN_TEST(test_codegen_tensor_opt_opaque_expr_absolute_untouched);
    RUN_TEST(test_codegen_signals_every_block_context);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
