/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_prelude.c
 * @brief The prelude (src/velo/lang/stdlib/prelude.velo): what the loader's
 *        implicit `from prelude import ...` gives each module, and what a
 *        module's own binding shadows. The native half of the pins is
 *        tests/lang_cases/codegen/84_prelude.velo.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/builtin_names.h" /* velo_lang_is_builtin_name */
#include "velo/lang/diag.h"          /* velo_lang_diag_list_t */
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/parser.h"
#include "velo/lang/prelude.h"        /* VELO_PRELUDE_HELPERS */
#include "velo/lang/prelude_tokens.h" /* velo_lang_prelude_tokens_fill */
#include "velo/lang/stdlib.h"         /* velo_lang_stdlib_source */
#include "velo/lang/typecheck.h"      /* velo_lang_typecheck_diags */
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "unity.h"

/* Fixtures share the cwd, so `from velo_pre_util import ...` resolves. */
#define MAIN "velo_pre_main.velo"
#define UTIL "velo_pre_util.velo"

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
    remove(MAIN);
    remove(UTIL);
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(data), fwrite(data, 1, strlen(data), f));
    fclose(f);
}

/* Load MAIN and run its `main` on the VM; its int result. */
static int64_t
run_main(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        diag.msg);
    velo_lang_loaded_free(&loaded);
    return v.as.i;
}

/* A sum over enumerate(xs, start) pairs, read by several cases: with
 * xs = [10, 20] and start 1 it is (1 + 10) + (2 + 20) = 33. */
#define SUM_PAIRS                                                              \
    "    mut t: int = 0\n"                                                     \
    "    for i, x in enumerate([10, 20], 1):\n"                                \
    "        t = t + i + x\n"                                                  \
    "    return t\n"

/* A prelude declaration named like a checker builtin would shadow the builtin
 * in every module, so no prelude export may carry one. */
void
test_prelude_exports_no_builtin_name(void)
{
    const char *src = velo_lang_stdlib_source("prelude", 7);
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_lexer_run(src, strlen(src), &toks);
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    size_t exports = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->text == NULL || d->kind == VELO_AST_IMPORT ||
            velo_ast_name_is_private(d->text, d->text_len)) {
            continue;
        }
        exports++;
        char name[64];
        snprintf(name, sizeof name, "%.*s", (int)d->text_len, d->text);
        TEST_ASSERT_FALSE_MESSAGE(
            velo_lang_is_builtin_name(d->text, d->text_len), name);
    }
    TEST_ASSERT_GREATER_THAN_size_t(0, exports);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* No import: the entry module calls enumerate. */
void
test_prelude_visible_without_import(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n" SUM_PAIRS);
    TEST_ASSERT_EQUAL_INT64(33, run_main());
}

/* An imported (non-entry) module sees the prelude too. */
void
test_prelude_visible_in_imported_module(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task pairs() -> int:\n    \"\"\"d\"\"\"\n" SUM_PAIRS);
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_pre_util import pairs\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pairs()\n");
    TEST_ASSERT_EQUAL_INT64(33, run_main());
}

/* A name a `*` import brings in shadows the prelude's: no collision, and the
 * call means the imported module's task. */
void
test_prelude_shadowed_by_star_import(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task enumerate(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_pre_util import *\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return enumerate(41)\n");
    TEST_ASSERT_EQUAL_INT64(42, run_main());
}

/* A named import of another module's `enumerate`, and an alias that binds the
 * name, each shadow the prelude's. */
void
test_prelude_shadowed_by_named_import(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task enumerate(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_pre_util import enumerate\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return enumerate(41)\n");
    TEST_ASSERT_EQUAL_INT64(42, run_main());
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_pre_util import twice as enumerate\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return enumerate(21)\n");
    TEST_ASSERT_EQUAL_INT64(42, run_main());
}

/* A dotted import's qualifier named like a prelude export shadows it, rather
 * than colliding with it ("names an imported module here"). */
void
test_prelude_shadowed_by_module_qualifier(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_pre_util as enumerate\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return enumerate.twice(21)\n");
    TEST_ASSERT_EQUAL_INT64(42, run_main());
}

/* Importing the prelude by name is legal and changes nothing. */
void
test_prelude_explicit_import(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from prelude import enumerate\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n" SUM_PAIRS);
    TEST_ASSERT_EQUAL_INT64(33, run_main());
}

/* Is @p imp's item list dispatch helpers alone, each under its reserved
 * alias (velo/lang/prelude.h), in row order? The loader reads only the
 * helpers the program can reach, so it may be some of the rows. */
static bool
items_are_helpers_only(const velo_ast_node_t *imp)
{
    static const struct {
        const char *real;
        const char *alias;
    } rows[] = {
#define HELPER_ROW(name, triggers) {"_" #name, VELO_PRELUDE_HELPER(name)},
        VELO_PRELUDE_HELPERS(HELPER_ROW)
#undef HELPER_ROW
    };
    size_t n = sizeof rows / sizeof rows[0];
    size_t r = 0;
    for (size_t k = 0; k < imp->items.count; k++, r++) {
        const velo_ast_node_t *nm = imp->items.items[k];
        while (r < n && (nm->text_len != strlen(rows[r].real) ||
                         memcmp(nm->text, rows[r].real, nm->text_len) != 0)) {
            r++;
        }
        if (r == n || nm->a == NULL ||
            nm->a->text_len != strlen(rows[r].alias) ||
            memcmp(nm->a->text, rows[r].alias, nm->a->text_len) != 0) {
            return false;
        }
    }
    return imp->items.count > 0;
}

/* The loader's synthetic import: one per module but the prelude, marked
 * `derived`, naming the prelude. A module that binds every public export
 * still gets one, carrying only the aliased dispatch helpers. */
void
test_prelude_synthetic_import_shape(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task enumerate(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n"
                     "task reversed(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n"
                     "task iter(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n"
                     "struct ListIter:\n    \"\"\"d\"\"\"\n    x: int\n"
                     "struct TaskFault:\n    \"\"\"d\"\"\"\n    x: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_pre_util import enumerate as e\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return e(0)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    const velo_ast_node_t *prog = loaded.merged;
    int prelude = -1;
    for (size_t m = 0; m < prog->nmod_paths; m++) {
        if (prog->mod_paths[m] != NULL &&
            strcmp(prog->mod_paths[m], "<prelude>") == 0) {
            prelude = (int)m;
        }
    }
    TEST_ASSERT_TRUE(prelude > 0);
    size_t main_imports = 0;
    size_t util_imports = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_IMPORT || !d->derived) {
            continue;
        }
        TEST_ASSERT_EQUAL_UINT16((uint16_t)prelude, d->import_from);
        TEST_ASSERT_NOT_EQUAL((uint16_t)prelude, d->mod_id);
        TEST_ASSERT_FALSE(d->flag);
        TEST_ASSERT_GREATER_THAN_size_t(0, d->items.count);
        if (d->mod_id == 0) {
            /* MAIN binds only `e`, so enumerate comes first, unaliased. */
            main_imports++;
            TEST_ASSERT_NULL(d->items.items[0]->a);
        } else {
            /* UTIL declares every public export. */
            util_imports++;
            TEST_ASSERT_TRUE(items_are_helpers_only(d));
        }
    }
    TEST_ASSERT_EQUAL_size_t(1, main_imports);
    TEST_ASSERT_EQUAL_size_t(1, util_imports);
    velo_lang_loaded_free(&loaded);
}

/* Every VELO_PRELUDE_HELPERS row names a private task of the prelude (the
 * loader also refuses to load without one). */
void
test_prelude_declares_every_helper(void)
{
    static const char *const helpers[] = {
#define HELPER_NAME(name, triggers) "_" #name,
        VELO_PRELUDE_HELPERS(HELPER_NAME)
#undef HELPER_NAME
    };
    const char *src = velo_lang_stdlib_source("prelude", 7);
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_lexer_run(src, strlen(src), &toks);
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    for (size_t h = 0; h < sizeof helpers / sizeof helpers[0]; h++) {
        bool found = false;
        for (size_t i = 0; i < prog->items.count; i++) {
            const velo_ast_node_t *d = prog->items.items[i];
            found = found || (d->kind == VELO_AST_TASK_DECL &&
                              d->text_len == strlen(helpers[h]) &&
                              memcmp(d->text, helpers[h], d->text_len) == 0);
        }
        TEST_ASSERT_TRUE_MESSAGE(found, helpers[h]);
    }
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* List ordering reaches the prelude's private helper from an imported module
 * that binds every public prelude name itself, and a module's own `_list_cmp`
 * neither shadows the helper nor collides with it. */
void
test_list_order_from_any_module(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task enumerate(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n"
                     "task below(a: List[int], b: List[int]) -> int:\n"
                     "    \"\"\"d\"\"\"\n"
                     "    if a < b:\n"
                     "        return 20\n"
                     "    return 0\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_pre_util import below\n"
                     "task _list_cmp(a: List[int], b: List[int]) -> int:\n"
                     "    \"\"\"Never called by `<`.\"\"\"\n"
                     "    return 1\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    mut t: int = below([1, 2], [1, 3])\n"
                     "    if [2] < [3]:\n"
                     "        t = t + 22\n"
                     "    if _list_cmp([2], [3]) < 0:\n"
                     "        t = t + 100\n"
                     "    return t\n");
    TEST_ASSERT_EQUAL_INT64(42, run_main());
}

/* The source-buffer entry loads the prelude like a file does. */
void
test_prelude_in_run_source_vm(void)
{
    const char *src = "\"\"\"App.\"\"\"\n"
                      "task main() -> int:\n    \"\"\"d\"\"\"\n" SUM_PAIRS;
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_run_source_vm(src, strlen(src), "main", &v, &diag), diag.msg);
    TEST_ASSERT_EQUAL_INT64(33, v.as.i);
}

/* A program that never calls iter() is told nothing about the prelude's
 * unused generic ListIter: no diagnostic at all, a note included (iter's
 * signature names it, so the unused-generic-struct note stays quiet). The
 * name `macro` makes the loader read the whole prelude. */
void
test_prelude_unused_generic_struct_is_silent(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    macro = 1\n"
                     "    return macro\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, &diag, &diags, NULL, NULL));
    TEST_ASSERT_EQUAL_size_t_MESSAGE(0, diags.count,
                                     diags.count > 0 ? diags.items[0].msg : "");
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

/* The generated token table is exactly a fresh lex of the embedded prelude:
 * every token (kind, lexeme bytes and position, line, col) and comment. */
void
test_prelude_token_table_matches_a_fresh_lex(void)
{
    const char *src = velo_lang_stdlib_source("prelude", 7);
    TEST_ASSERT_NOT_NULL(src);
    size_t len = strlen(src);
    velo_token_list_t lexed;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(src, len, &lexed));
    velo_token_list_t table;
    TEST_ASSERT_TRUE(velo_lang_prelude_tokens_fill(src, len, &table));
    TEST_ASSERT_EQUAL_size_t(lexed.count, table.count);
    TEST_ASSERT_EQUAL_size_t(lexed.source_len, table.source_len);
    for (size_t i = 0; i < lexed.count; i++) {
        const velo_token_t *a = &lexed.tokens[i];
        const velo_token_t *b = &table.tokens[i];
        TEST_ASSERT_EQUAL_INT(a->kind, b->kind);
        TEST_ASSERT_EQUAL_UINT32(a->length, b->length);
        TEST_ASSERT_EQUAL_UINT32(a->line, b->line);
        TEST_ASSERT_EQUAL_UINT32(a->col, b->col);
        TEST_ASSERT_EQUAL(a->lexeme == NULL, b->lexeme == NULL);
        if (a->lexeme != NULL) {
            TEST_ASSERT_EQUAL(a->lexeme - lexed.source,
                              b->lexeme - table.source);
        }
    }
    TEST_ASSERT_EQUAL_size_t(lexed.comment_count, table.comment_count);
    for (size_t i = 0; i < lexed.comment_count; i++) {
        const velo_comment_t *a = &lexed.comments[i];
        const velo_comment_t *b = &table.comments[i];
        TEST_ASSERT_EQUAL(a->text - lexed.source, b->text - table.source);
        TEST_ASSERT_EQUAL_UINT32(a->len, b->len);
        TEST_ASSERT_EQUAL_UINT32(a->line, b->line);
        TEST_ASSERT_EQUAL(a->trailing, b->trailing);
    }
    velo_token_list_destroy(&lexed);
    velo_token_list_destroy(&table);
}

/* A load takes the prelude's tokens from the table, not from the lexer, and
 * a program that reaches nothing of it copies no token at all. */
void
test_prelude_load_uses_the_token_table(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n" SUM_PAIRS);
    size_t before = velo_lang_prelude_tokens_fill_count();
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    TEST_ASSERT_EQUAL_size_t(before + 1, velo_lang_prelude_tokens_fill_count());
    velo_lang_loaded_free(&loaded);
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return 0\n");
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    TEST_ASSERT_EQUAL_size_t(before + 1, velo_lang_prelude_tokens_fill_count());
    velo_lang_loaded_free(&loaded);
}

/* Any other source is not the table's: the fill refuses it (the loader then
 * lexes), whether it differs in length or only in one byte. A Debug build
 * prints the stale-table note for each. */
void
test_prelude_token_table_refuses_another_source(void)
{
    const char *src = velo_lang_stdlib_source("prelude", 7);
    TEST_ASSERT_NOT_NULL(src);
    size_t len = strlen(src);
    velo_token_list_t t;
    TEST_ASSERT_FALSE(velo_lang_prelude_tokens_fill(src, len - 1, &t));
    TEST_ASSERT_NULL(t.tokens);
    char *edited = malloc(len + 1);
    TEST_ASSERT_NOT_NULL(edited);
    memcpy(edited, src, len + 1);
    edited[len - 2] = edited[len - 2] == 'x' ? 'y' : 'x';
    TEST_ASSERT_FALSE(velo_lang_prelude_tokens_fill(edited, len, &t));
    TEST_ASSERT_NULL(t.tokens);
    free(edited);
}

/* The prelude's module id in @p prog, or -1 when the loader did not read it. */
static int
prelude_mod(const velo_ast_node_t *prog)
{
    for (size_t m = 0; m < prog->nmod_paths; m++) {
        if (prog->mod_paths[m] != NULL &&
            strcmp(prog->mod_paths[m], "<prelude>") == 0) {
            return (int)m;
        }
    }
    return -1;
}

/* Does the loaded @p prog hold the prelude's declaration @p name? */
static bool
prelude_holds(const velo_ast_node_t *prog, const char *name)
{
    int pm = prelude_mod(prog);
    for (size_t i = 0; pm >= 0 && i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_IMPORT && d->mod_id == (uint16_t)pm &&
            d->text != NULL && d->text_len == strlen(name) &&
            memcmp(d->text, name, d->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* Load MAIN as a `main` whose body is @p body (not checked: the choice of
 * prelude declarations is the loader's). */
static void
load_body(const char *body, velo_lang_loaded_t *loaded)
{
    char src[512];
    snprintf(src, sizeof src,
             "\"\"\"App.\"\"\"\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    mut t = [1]\n%s    return 0\n",
             body);
    write_file(MAIN, src);
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, loaded, &diag), diag.msg);
}

/* A program that reaches nothing of the prelude compiles without it: one
 * module parsed, no implicit import. */
void
test_prelude_not_read_when_unreached(void)
{
    velo_lang_loaded_t loaded;
    load_body("    t.append(2)\n    for x in t:\n        t[0] = x\n", &loaded);
    const velo_ast_node_t *prog = loaded.merged;
    TEST_ASSERT_EQUAL_INT(-1, prelude_mod(prog));
    for (size_t i = 0; i < prog->items.count; i++) {
        TEST_ASSERT_FALSE(prog->items.items[i]->kind == VELO_AST_IMPORT &&
                          prog->items.items[i]->derived);
    }
    velo_lang_loaded_free(&loaded);
}

/* The loader reads what the program reaches and what that names: `sorted`
 * reaches the three _sorted helpers, and _sorted_lt's body names
 * _sorted_by_keys; nothing else comes along. */
void
test_prelude_reads_only_what_is_reached(void)
{
    velo_lang_loaded_t loaded;
    load_body("    t = sorted(t)\n", &loaded);
    const velo_ast_node_t *prog = loaded.merged;
    TEST_ASSERT_TRUE(prelude_mod(prog) > 0);
    TEST_ASSERT_TRUE(prelude_holds(prog, "_sorted"));
    TEST_ASSERT_TRUE(prelude_holds(prog, "_sorted_lt"));
    TEST_ASSERT_TRUE(prelude_holds(prog, "_sorted_by_keys"));
    TEST_ASSERT_FALSE(prelude_holds(prog, "_zip2"));
    TEST_ASSERT_FALSE(prelude_holds(prog, "enumerate"));
    TEST_ASSERT_FALSE(prelude_holds(prog, "TaskFault"));
    velo_lang_loaded_free(&loaded);
}

/* `in` is a helper's trigger only as the operator, never a `for`'s own (in a
 * statement or a comprehension, at any bracket depth). */
void
test_prelude_for_in_is_not_the_operator(void)
{
    velo_lang_loaded_t loaded;
    load_body("    for (a, b) in [(1, 2)]:\n"
              "        t = [x for x in [a, b]]\n",
              &loaded);
    TEST_ASSERT_FALSE(prelude_holds(loaded.merged, "_in_opt"));
    velo_lang_loaded_free(&loaded);
    load_body("    for x in t:\n        b = x not in t\n", &loaded);
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "_in_opt"));
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "_in_eq"));
    velo_lang_loaded_free(&loaded);
}

/* A slice is `_set_slice`'s trigger only as an assignment target, a
 * parenthesized one included. */
void
test_prelude_slice_assignment(void)
{
    velo_lang_loaded_t loaded;
    load_body("    print(t[0:1])\n    t[0] = 2\n", &loaded);
    TEST_ASSERT_FALSE(prelude_holds(loaded.merged, "_set_slice"));
    velo_lang_loaded_free(&loaded);
    load_body("    (t[0:1]) = [2]\n", &loaded);
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "_set_slice"));
    velo_lang_loaded_free(&loaded);
}

/* An f-string's expressions are read too, and ListIter comes with iter. */
void
test_prelude_fstring_and_struct_pull(void)
{
    velo_lang_loaded_t loaded;
    load_body("    print(f\"{zip(t, t)}\")\n", &loaded);
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "_zip2"));
    velo_lang_loaded_free(&loaded);
    load_body("    print(ListIter)\n", &loaded);
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "ListIter"));
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "iter"));
    velo_lang_loaded_free(&loaded);
}

/* Code made at check time (a `@derive`, a `@macro`, a Mock) is not in any
 * token: the loader reads the whole prelude for it. */
void
test_prelude_whole_for_derive(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "@derive[eq]\n"
                     "struct P:\n    \"\"\"d\"\"\"\n    x: int\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return 0\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    static const char *const helpers[] = {
#define HELPER_NAME(name, triggers) "_" #name,
        VELO_PRELUDE_HELPERS(HELPER_NAME)
#undef HELPER_NAME
    };
    for (size_t h = 0; h < sizeof helpers / sizeof helpers[0]; h++) {
        TEST_ASSERT_TRUE_MESSAGE(prelude_holds(loaded.merged, helpers[h]),
                                 helpers[h]);
    }
    TEST_ASSERT_TRUE(prelude_holds(loaded.merged, "TaskFault"));
    velo_lang_loaded_free(&loaded);
}

/* One statement spelling trigger @p w, written into @p buf. */
static void
trigger_stmt(const char *w, char *buf, size_t cap)
{
    if (strcmp(w, "for+for") == 0) {
        snprintf(buf, cap, "    t = [x for y in [t] for x in y]\n");
    } else if (strcmp(w, "in") == 0) {
        snprintf(buf, cap, "    b = 1 in t\n");
    } else if (strcmp(w, "del") == 0) {
        snprintf(buf, cap, "    del t[0]\n");
    } else if (strcmp(w, "[:]=") == 0) {
        snprintf(buf, cap, "    t[0:1] = [2]\n");
    } else if (w[0] == '_' || (w[0] >= 'a' && w[0] <= 'z') ||
               (w[0] >= 'A' && w[0] <= 'Z')) {
        snprintf(buf, cap, "    b = %s\n", w);
    } else {
        snprintf(buf, cap, "    b = 1 %s 2\n", w);
    }
}

/* Every trigger of every VELO_PRELUDE_HELPERS row reads its helper: a
 * spelling the scan does not see would leave a checker rewrite without its
 * helper. */
void
test_prelude_every_trigger_reads_its_helper(void)
{
    static const struct {
        const char *real;
        const char *triggers;
    } rows[] = {
#define HELPER_ROW(name, triggers) {"_" #name, triggers},
        VELO_PRELUDE_HELPERS(HELPER_ROW)
#undef HELPER_ROW
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        char words[64];
        snprintf(words, sizeof words, "%s", rows[r].triggers);
        for (char *w = strtok(words, " "); w != NULL; w = strtok(NULL, " ")) {
            char stmt[96];
            trigger_stmt(w, stmt, sizeof stmt);
            velo_lang_loaded_t loaded;
            load_body(stmt, &loaded);
            char msg[128];
            snprintf(msg, sizeof msg, "%s by `%s`", rows[r].real, w);
            TEST_ASSERT_TRUE_MESSAGE(prelude_holds(loaded.merged, rows[r].real),
                                     msg);
            velo_lang_loaded_free(&loaded);
        }
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_prelude_exports_no_builtin_name);
    RUN_TEST(test_prelude_visible_without_import);
    RUN_TEST(test_prelude_visible_in_imported_module);
    RUN_TEST(test_prelude_shadowed_by_star_import);
    RUN_TEST(test_prelude_shadowed_by_named_import);
    RUN_TEST(test_prelude_shadowed_by_module_qualifier);
    RUN_TEST(test_prelude_explicit_import);
    RUN_TEST(test_prelude_synthetic_import_shape);
    RUN_TEST(test_prelude_declares_every_helper);
    RUN_TEST(test_list_order_from_any_module);
    RUN_TEST(test_prelude_in_run_source_vm);
    RUN_TEST(test_prelude_unused_generic_struct_is_silent);
    RUN_TEST(test_prelude_token_table_matches_a_fresh_lex);
    RUN_TEST(test_prelude_token_table_refuses_another_source);
    RUN_TEST(test_prelude_load_uses_the_token_table);
    RUN_TEST(test_prelude_not_read_when_unreached);
    RUN_TEST(test_prelude_reads_only_what_is_reached);
    RUN_TEST(test_prelude_for_in_is_not_the_operator);
    RUN_TEST(test_prelude_slice_assignment);
    RUN_TEST(test_prelude_fstring_and_struct_pull);
    RUN_TEST(test_prelude_whole_for_derive);
    RUN_TEST(test_prelude_every_trigger_reads_its_helper);
    return UNITY_END();
}
