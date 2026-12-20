/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_memo.c
 * @brief The memoized whole-program predicates of the C emitter answer what
 * their unmemoized walks answer (gitea #1390).
 *
 * program_has_tls, program_has_chan_of_container_of_struct,
 * program_deepcopies_container_of and program_uses_struct_set_of / _dict_of
 * cache their answer on the cg_t. Each row loads a lang case, builds a cg_t
 * over its checked program, and compares the memoized answer, asked twice, with
 * the walk for every struct declaration and every container ctype, and the
 * channel memo also under a generic instance's substitution. A fresh cg_t over
 * a second program must not inherit the first one's answers.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"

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

static const cg_ctype_t k_fts[] = {CT_OTHER, CT_LIST_I64, CT_DICT_SI,
                                   CT_DICT_II, CT_SET_STRUCT};

/* Returns how many (struct, ctype) pairs, plus keyed-container and deepcopy
 * answers, were true. */
static int
compare_loaded(velo_lang_loaded_t *loaded_p, velo_lang_eval_diag_t *dg,
               const char *name, bool expect_tls)
{
    velo_lang_loaded_t loaded = *loaded_p;
    velo_lang_eval_diag_t diag = *dg;
    velo_error_code_t rc;
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);

    cg_t cg = {.prog = loaded.merged};
    velo_arena_init(&cg.cx_arena, 0);
    bool tls = program_has_tls_walk(&cg);
    TEST_ASSERT_EQUAL_INT_MESSAGE(expect_tls, tls, name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(tls, program_has_tls(&cg), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(tls, program_has_tls(&cg), name);

    int trues = 0;
    int keyed = 0;
    for (size_t i = 0; i < cg.prog->items.count; i++) {
        const velo_ast_node_t *d = cg.prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        bool sw = program_uses_struct_set_of_walk(&cg, d);
        bool dw = program_uses_struct_dict_of_walk(&cg, d);
        for (int rep = 0; rep < 2; rep++) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                sw, program_uses_struct_set_of(&cg, d), name);
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                dw, program_uses_struct_dict_of(&cg, d), name);
        }
        keyed += (sw ? 1 : 0) + (dw ? 1 : 0);
        for (size_t k = 0; k < sizeof k_fts / sizeof k_fts[0]; k++) {
            bool dcw = program_deepcopies_container_of_walk(&cg, d, k_fts[k]);
            for (int rep = 0; rep < 2; rep++) {
                TEST_ASSERT_EQUAL_INT_MESSAGE(
                    dcw, program_deepcopies_container_of(&cg, d, k_fts[k]),
                    name);
            }
            keyed += dcw ? 1 : 0;
            bool want =
                program_has_chan_of_container_of_struct_walk(&cg, d, k_fts[k]);
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                want, program_has_chan_of_container_of_struct(&cg, d, k_fts[k]),
                name);
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                want, program_has_chan_of_container_of_struct(&cg, d, k_fts[k]),
                name);
            trues += want ? 1 : 0;
        }
    }
    velo_arena_fini(&cg.cx_arena);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return trues + keyed;
}

static int
compare_case(const char *group, const char *name, bool expect_tls)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_case_load(group, name, &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    return compare_loaded(&loaded, &diag, name, expect_tls);
}

static void
test_memo_matches_walk_chan_of_container(void)
{
    TEST_ASSERT_GREATER_THAN_INT(
        0, compare_case("codegen", "chan_byref_list_of_struct", false));
    TEST_ASSERT_GREATER_THAN_INT(
        0, compare_case("codegen", "chan_byref_protocol_and_struct_containers",
                        false));
}

static void
test_memo_matches_walk_reply_and_set_payloads(void)
{
    TEST_ASSERT_GREATER_THAN_INT(
        0, compare_case("codegen", "copygen_reply_crossings", false));
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src("\"\"\"m\"\"\"\n"
                           "@derive[eq, hash]\n"
                           "struct P:\n"
                           "    x: int\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    ch: Chan[Set[P]] = Chan()\n"
                           "    dc: Chan[Dict[str, P]] = Chan()\n"
                           "    return 0\n",
                           "memo_set", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    TEST_ASSERT_GREATER_THAN_INT(
        0, compare_loaded(&loaded, &diag, "memo_set", false));
}

static void
test_memo_matches_walk_keyed_and_deepcopy(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src("\"\"\"m\"\"\"\n"
                           "@derive[eq, hash]\n"
                           "struct P:\n"
                           "    x: int\n"
                           "@derive[eq, hash]\n"
                           "struct Q:\n"
                           "    x: int\n"
                           "struct R:\n"
                           "    x: int\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    s: Set[P] = {P(1)}\n"
                           "    d: Dict[Q, int] = {Q(1): 2}\n"
                           "    l: List[R] = [R(1)]\n"
                           "    c: List[R] = l.deepcopy()\n"
                           "    return len(c) + len(s) + len(d)\n",
                           "memo_keyed", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(
        3, compare_loaded(&loaded, &diag, "memo_keyed", false));
}

/* A generic struct with channel-sending methods, instantiated as Bag[P]
 * (its methods are specialized, so each payload is concrete), and a generic
 * Holder[T] whose instance a test binds. */
static const char k_bag_src[] =
    "\"\"\"m\"\"\"\n"
    "@derive[eq, hash]\n"
    "struct P:\n"
    "    x: int\n"
    "struct Bag[T]:\n"
    "    xs: List[T]\n"
    "    def dup(self) -> int:\n"
    "        \"\"\"d\"\"\"\n"
    "        ch: Chan[List[T]] = Chan()\n"
    "        send(ch, self.xs)\n"
    "        return len(recv(ch))\n"
    "    def uniq(self) -> int:\n"
    "        \"\"\"u\"\"\"\n"
    "        ch: Chan[Set[T]] = Chan()\n"
    "        send(ch, {self.xs[0].deepcopy()})\n"
    "        return len(recv(ch))\n"
    "    def index(self) -> int:\n"
    "        \"\"\"i\"\"\"\n"
    "        ch: Chan[Dict[str, T]] = Chan()\n"
    "        send(ch, {\"a\": self.xs[0]})\n"
    "        return len(recv(ch))\n"
    "struct Holder[T]:\n"
    "    n: int\n"
    "    v: T\n"
    "task use(h: Holder[P]) -> int:\n"
    "    \"\"\"u\"\"\"\n"
    "    return h.n\n"
    "task main() -> int:\n"
    "    \"\"\"d\"\"\"\n"
    "    b = Bag([P(1), P(2)])\n"
    "    return b.dup() + b.uniq() + b.index() + use(Holder(1, P(3)))\n";

static void
test_memo_matches_walk_local_deepcopy(void)
{
    TEST_ASSERT_GREATER_THAN_INT(
        0, compare_case("codegen", "deepcopy_local_struct_containers", false));
}

static void
test_memo_matches_walk_generic_struct(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src(k_bag_src, "memo_bag", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    /* P's List, Set and Dict channel payloads and CT_OTHER over them, and
     * the Set of P uniq builds. */
    TEST_ASSERT_EQUAL_INT(5, compare_loaded(&loaded, &diag, "memo_bag", false));
}

/* Asked under a generic instance's substitution (struct_is_graph_node_inst
 * binds one), the answer is the walk's under that binding, and the first ask
 * there must not build the memo with the binding in force (the collect's
 * tsubst_assert_unbound catches that, so only in a build with assertions). */
static void
test_memo_matches_walk_under_binding(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_case_load_src(k_bag_src, "memo_bag_bound", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);

    cg_t cg = {.prog = loaded.merged};
    velo_arena_init(&cg.cx_arena, 0);
    const velo_ast_node_t *holder = NULL;
    const struct velo_lang_type *inst = NULL;
    for (size_t i = 0; i < cg.prog->items.count; i++) {
        const velo_ast_node_t *d = cg.prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && d->text_len == 6 &&
            memcmp(d->text, "Holder", 6) == 0) {
            holder = d;
        }
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 3 &&
            memcmp(d->text, "use", 3) == 0 && d->items.count > 0) {
            inst = d->items.items[0]->rtype;
        }
    }
    TEST_ASSERT_NOT_NULL(holder);
    TEST_ASSERT_NOT_NULL(inst);
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(holder, inst, sub);
    TEST_ASSERT_EQUAL_INT(1, nsub);
    tsubst_saved_t saved = tsubst_bind(sub, nsub);
    int trues = 0;
    for (size_t i = 0; i < cg.prog->items.count; i++) {
        const velo_ast_node_t *d = cg.prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        for (size_t k = 0; k < sizeof k_fts / sizeof k_fts[0]; k++) {
            bool want =
                program_has_chan_of_container_of_struct_walk(&cg, d, k_fts[k]);
            TEST_ASSERT_EQUAL_INT(want, program_has_chan_of_container_of_struct(
                                            &cg, d, k_fts[k]));
            trues += want ? 1 : 0;
        }
    }
    tsubst_restore(saved);
    TEST_ASSERT_EQUAL_INT(4, trues);
    velo_arena_fini(&cg.cx_arena);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

static void
write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(text), fwrite(text, 1, strlen(text), f));
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

/* cg_names_find (codegen_names.c): the by-name index answers
 * find_struct_by_name and find_task_by_name as the scan of every item does,
 * through an alias, beside a same-named local and from the declaring
 * module. */
static void
test_names_index_matches_the_scan(void)
{
    write_text("velo_cgn_geo.velo",
               "\"\"\"g\"\"\"\n"
               "struct Point:\n    \"\"\"p\"\"\"\n    x: int\n\n"
               "task scale(n: int) -> int:\n    \"\"\"s\"\"\"\n"
               "    return n * 3\n");
    write_text("velo_cgn_app.velo",
               "\"\"\"a\"\"\"\n"
               "from velo_cgn_geo import Point as GPoint, scale as triple\n"
               "struct Point:\n    \"\"\"p\"\"\"\n    tag: int\n\n"
               "task main() -> int:\n    \"\"\"m\"\"\"\n"
               "    g: GPoint = GPoint(3)\n"
               "    return g.x + triple(4) + Point(7).tag\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_lang_load_file("velo_cgn_app.velo", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    cg_t cg = {.prog = loaded.merged};
    static const char *const names[] = {"GPoint", "Point", "triple",
                                        "scale",  "main",  "nothing"};
    enum { N = sizeof names / sizeof names[0] };
    const velo_ast_node_t *want[2][N][2];
    uint16_t geo = 0;
    for (int pass = 0; pass < 2; pass++) {
        cg.names = pass == 1 ? cg_names_create(cg.prog) : NULL;
        TEST_ASSERT_TRUE(pass == 0 || cg.names != NULL);
        for (uint16_t m = 0; m < 2; m++) {
            cg_ftbn_reset();
            for (int i = 0; i < N; i++) {
                uint32_t len = (uint32_t)strlen(names[i]);
                const velo_ast_node_t *s =
                    find_struct_by_name(&cg, m, names[i], len);
                const velo_ast_node_t *t =
                    find_task_by_name(&cg, m, names[i], len);
                if (pass == 0) {
                    want[m][i][0] = s;
                    want[m][i][1] = t;
                } else {
                    TEST_ASSERT_TRUE_MESSAGE(want[m][i][0] == s, names[i]);
                    TEST_ASSERT_TRUE_MESSAGE(want[m][i][1] == t, names[i]);
                }
            }
        }
        cg_names_destroy(cg.names);
        cg.names = NULL;
        if (pass == 0) {
            TEST_ASSERT_NOT_NULL(want[0][0][0]); /* GPoint: geo's Point */
            geo = want[0][0][0]->mod_id;
        }
    }
    cg_ftbn_reset();
    TEST_ASSERT_NOT_EQUAL(0, geo);
    TEST_ASSERT_TRUE(want[0][1][0] != NULL && want[0][1][0]->mod_id == 0);
    TEST_ASSERT_TRUE(want[0][2][1] != NULL && want[0][2][1]->mod_id == geo);
    TEST_ASSERT_NULL(want[0][3][1]); /* `scale` is reached only as triple */
    TEST_ASSERT_NULL(want[0][5][0]);
    if (geo == 1) {
        /* from geo, Point is its own and `scale` its own task */
        TEST_ASSERT_TRUE(want[1][1][0] == want[0][0][0]);
        TEST_ASSERT_TRUE(want[1][3][1] == want[0][2][1]);
    }
    velo_lang_loaded_free(&loaded);
    remove("velo_cgn_geo.velo");
    remove("velo_cgn_app.velo");
}

static void
test_memo_matches_walk_without_channels(void)
{
    TEST_ASSERT_EQUAL_INT(0, compare_case("gen_plan", "gp_liveness", false));
}

static void
test_memo_matches_walk_tls(void)
{
    (void)compare_case("codegen", "tls_rewind_loops", true);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_memo_matches_walk_chan_of_container);
    RUN_TEST(test_memo_matches_walk_reply_and_set_payloads);
    RUN_TEST(test_memo_matches_walk_keyed_and_deepcopy);
    RUN_TEST(test_memo_matches_walk_local_deepcopy);
    RUN_TEST(test_memo_matches_walk_generic_struct);
    RUN_TEST(test_memo_matches_walk_under_binding);
    RUN_TEST(test_memo_matches_walk_without_channels);
    RUN_TEST(test_memo_matches_walk_tls);
    RUN_TEST(test_names_index_matches_the_scan);
    return UNITY_END();
}
