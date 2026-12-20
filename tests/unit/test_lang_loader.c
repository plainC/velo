/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_loader.c
 * @brief Unit tests for the multi-file loader (loader.h).
 *
 * Writes a small module set to the test working directory, then exercises
 * `from … import`: resolution + merge (cross-module call runs), per-module
 * provenance inheritance, a missing imported name, a missing module file, an
 * import cycle (must terminate), and a duplicate name across modules.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_visible_from, velo_ast_reachable_as */
#include "velo/lang/ast_imports.h" /* the import-scope index */
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/loader.h"
#include "velo/lang/native.h" /* velo_lang_native_find (the builtin table) */
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "unity.h"

/* All fixtures share this directory (the cwd), so `from velo_ldr_util import …`
 * resolves to velo_ldr_util.velo beside the importer. */
#define MAIN "velo_ldr_main.velo"
#define UTIL "velo_ldr_util.velo"
#define A "velo_ldr_a.velo"
#define B "velo_ldr_b.velo"
/* Deliberately named for a STANDARD module, to prove it cannot shadow one. */
#define IMPOSTOR "math.velo"

void
setUp(void)
{
    velo_scheduler_reset_ids(); /* the loader spins an engine per file read */
}

void
tearDown(void)
{
    remove(MAIN);
    remove(UTIL);
    remove(A);
    remove(B);
    remove(IMPOSTOR);
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(data), fwrite(data, 1, strlen(data), f));
    fclose(f);
}

/* The driver's front-end check records types and frees them; the VM then
 * records its own. A node the VM's check reaches fewer times than the first
 * (a loop body, a desugared `for i, q in enumerate(ys)` target) must not keep
 * the freed stamp: under ASan this read freed type memory in compile. */
void
test_recording_check_leaves_no_stale_stamps_for_the_vm(void)
{
    write_file(MAIN, "\"\"\"m\"\"\"\n"
                     "struct P:\n    \"\"\"A point.\"\"\"\n    a: int\n\n"
                     "task each(xs: List[P]) -> yields P:\n"
                     "    \"\"\"The caller's elements.\"\"\"\n"
                     "    for x in xs:\n        yield x\n\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    mut ys = [P(1), P(2)]\n"
                     "    for q in each(ys):\n        mut m = q\n"
                     "        m.a = 6\n"
                     "    for i, q in enumerate(ys):\n        mut m = q\n"
                     "        m.a = i\n"
                     "    return ys[1].a\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_typeinfo_free(types);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
    velo_lang_loaded_free(&loaded);
}

void
test_load_merge_and_run(void)
{
    write_file(UTIL, "\"\"\"Helpers.\n@author Alice\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"Doubles.\"\"\"\n"
                     "    return n * 2\n\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import twice, inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return twice(inc(20))\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));

    /* Cross-module call runs in one table: twice(inc(20)) = 42. */
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);

    /* An imported task inherits ITS module's provenance (@author Alice).
     * Type-check first: the task bodies contain binary operators (`n * 2`,
     * `n + 1`) that compile to typed opcodes off node->rtype, and an
     * un-typechecked compile of a binary operator is now a compile error. */
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(loaded.merged, &program, NULL));
    bool saw_twice = false;
    for (size_t i = 0; i < program.count; i++) {
        const velo_task_info_t *info = velo_lang_program_task_info(&program, i);
        if (strcmp(info->name, "twice") == 0) {
            saw_twice = true;
            TEST_ASSERT_EQUAL_STRING("Alice", info->author);
        }
        if (strcmp(info->name, "main") == 0) {
            /* main's module (App.) has no @author -> stays NULL. */
            TEST_ASSERT_NULL(info->author);
        }
    }
    TEST_ASSERT_TRUE(saw_twice);
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #605: the checker refuses a call, spawn or value of the program-ENTRY
 * `main` (mod 0, top-level) -- an imported module's own `main` is an
 * ordinary task and stays callable, spawnable and usable as a value through
 * its module path. 5 (call) + 5 (spawn) + 5 (value) = 15 on the VM; the
 * call + spawn shape is also parity-checked native in the #605 slice. */
void
test_imported_module_main_stays_callable(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"Five.\"\"\"\n"
                     "    return 5\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    a = velo_ldr_util.main()\n"
                     "    g = velo_ldr_util.main\n"
                     "    with Domain() as d:\n"
                     "        f = spawn velo_ldr_util.main() inside d\n"
                     "        b: int = await f\n"
                     "    return a + b + g()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_typeinfo_free(types);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(15, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* gitea #605, the cycle route (review Should-fix): a module that imports the
 * MAIN file back reaches the real entry (it keeps mod_id 0) -- the dotted
 * value `velo_ldr_main.main` is refused like the flat `f = main`, and the
 * dotted call is refused through check_task_sig_call. Before the dotted arm
 * was wired, the value case ran and a call through it recursed on the VM. */
static int
check_cycle_entry_use(const char *body)
{
    char util[512];
    snprintf(util, sizeof util,
             "\"\"\"Helpers.\"\"\"\n"
             "import velo_ldr_main\n"
             "task back() -> int:\n    \"\"\"Back.\"\"\"\n"
             "%s",
             body);
    write_file(UTIL, util);
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import back\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return back()\n");
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    int rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    if (rc == VELO_ERROR_LANG_TYPE) {
        TEST_ASSERT_NOT_NULL(strstr(diag.msg, "the entry 'main' cannot"));
    }
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return rc;
}

void
test_cycle_import_entry_main_refused(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_cycle_entry_use("    g = velo_ldr_main.main\n    return 1\n"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        check_cycle_entry_use("    return velo_ldr_main.main()\n"));
}

/* A generator expression handed to a module's own `join` or to an import
 * aliased `sum` is refused: only the builtin consumers take every element
 * (gitea #1268). */
static void
check_genexp_module_consumer(const char *import, const char *call)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task join(xs: List[str]) -> str:\n    \"\"\"J.\"\"\"\n"
                     "    return xs[0]\n"
                     "task first(xs: List[int]) -> int:\n    \"\"\"F.\"\"\"\n"
                     "    return xs[0]\n");
    char main_src[512];
    snprintf(main_src, sizeof main_src,
             "\"\"\"App.\"\"\"\n%s\n"
             "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
             "    xs: List[int] = [3, 1, 2]\n"
             "    print(%s)\n    return 0\n",
             import, call);
    write_file(MAIN, main_src);
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_types(loaded.merged, &diag, &types));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "an argument only of the builtin sum"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

void
test_genexp_module_consumer_refused(void)
{
    check_genexp_module_consumer("import velo_ldr_util",
                                 "velo_ldr_util.join(str(x) for x in xs)");
    check_genexp_module_consumer("from velo_ldr_util import first as sum",
                                 "sum(x for x in xs)");
}

/* A comprehension over a user generator reached through the prelude
 * (enumerate's argument) or calling user code through it (a `key=` helper)
 * is refused like a direct one (gitea #1397). */
static void
check_prelude_comp_over_generator(const char *expr)
{
    char main_src[1024];
    snprintf(main_src, sizeof main_src,
             "\"\"\"App.\"\"\"\n"
             "task gen(n: int) -> yields int:\n    \"\"\"G.\"\"\"\n"
             "    for i in range(n):\n        print(\"gen\", i)\n"
             "        yield i\n"
             "task noisy(x: int) -> int:\n    \"\"\"N.\"\"\"\n"
             "    print(\"noisy\", x)\n    return x\n"
             "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
             "    print(%s)\n    return 0\n",
             expr);
    write_file(MAIN, main_src);
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_types(loaded.merged, &diag, &types));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "Python runs them between the generator's"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

void
test_prelude_comp_over_generator_refused(void)
{
    check_prelude_comp_over_generator(
        "[noisy(x) for i, x in enumerate(gen(2))]");
    check_prelude_comp_over_generator(
        "[max([x, 1], key=noisy) for x in gen(2)]");
}

/* gitea #717, the dotted route: a generator of an imported module read as a
 * function value (`velo_ldr_util.gen`) is refused like the flat `g`. */
void
test_dotted_generator_value_refused(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task gen(n: int) -> yields int:\n    \"\"\"G.\"\"\"\n"
                     "    yield n\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    f: (int) -> List[int] = velo_ldr_util.gen\n"
                     "    return len(f(1))\n");
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_types(loaded.merged, &diag, &types));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "is a generator and cannot be used as a function"),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

void
test_star_import_runs(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import *\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(inc(40))\n");
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
}

void
test_missing_imported_name(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import nope\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_loaded_free(&loaded);
}

void
test_missing_module_file(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_absent import x\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_loaded_free(&loaded);
}

void
test_import_cycle_terminates(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "from velo_ldr_b import bb\n"
                  "task main() -> int:\n    \"\"\"d\"\"\"\n    return bb()\n"
                  "task aa() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    write_file(B,
               "\"\"\"B.\"\"\"\n"
               "from velo_ldr_a import aa\n"
               "task bb() -> int:\n    \"\"\"d\"\"\"\n    return aa() + 10\n");
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_load_file(A, &loaded, NULL));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(11, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* A module may declare NOTHING. `from empty import *` then brings in no names,
 * which must be a quiet no-op rather than an error or a crash: the wildcard's
 * arm reads "every name of that module", and every name of that module is none.
 *
 * The merge is where this could go wrong — an import node with an empty name
 * list, a module contributing zero decls to the count/fill pair, and a
 * visibility rule asked about a module nobody declares anything in. */
void
test_empty_module_import(void)
{
    write_file(UTIL,
               "\"\"\"A module with a docstring and nothing else.\"\"\"\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import *\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 7\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* …and asking an empty module for a NAME is an ordinary missing-name error, not
 * a crash or a vacuous success. The wildcard arm above brings in nothing
 * quietly; this arm must still say so. */
void
test_empty_module_named_import_fails(void)
{
    write_file(UTIL,
               "\"\"\"A module with a docstring and nothing else.\"\"\"\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import missing_fn\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "missing_fn"));
    velo_lang_loaded_free(&loaded);
}

/* A module that imports ITSELF — the degenerate cycle. It terminates for the
 * same reason test_import_cycle_terminates does (a file already being loaded is
 * not re-read), and it must also RESOLVE: the self-import names a task the
 * module already declares, and a module always sees its own declarations, so
 * the import adds nothing and takes nothing away.
 *
 * Not a duplicate-declaration error either, which is the trap: the name is
 * declared once and imported once, and #26's collision rule rejects exactly
 * that shape — but only when the import is from ANOTHER module. */
void
test_self_import_terminates(void)
{
    write_file(UTIL,
               "\"\"\"Imports itself.\"\"\"\n"
               "from velo_ldr_util import self_fn\n"
               "task self_fn() -> int:\n    \"\"\"d\"\"\"\n    return 3\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import self_fn\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return self_fn()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* A module importing back into MAIN closes the cycle at module 0 — the one
 * module that has no import naming it, because nobody can import the entry.
 *
 * That is the case the C backend's module qualifier resolves by SHORT-CIRCUIT
 * (`mod_import_of` answers NULL for module 0), so main's declarations stay
 * unqualified even while an imported module calls into them. Pinned here
 * because a merged program is the only place the loader's `import_from == 0`
 * arises, and it took a review to notice it was reachable at all. */
void
test_cycle_back_into_main(void)
{
    write_file(UTIL, "\"\"\"Calls back into the entry.\"\"\"\n"
                     "from velo_ldr_main import from_main\n"
                     "task helper_fn() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return from_main() + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import helper_fn\n"
                     "task from_main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return 40\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return helper_fn()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(41, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* `from m import main` with NO local main is not a runnable program. The entry
 * is the MAIN module's `main`, or there is none — importing a module is not a
 * way to run it. This behavior CHANGED at #26 (at f64f2ee the imported main
 * ran), so it is pinned: the VM refuses with a clear message rather than
 * running an imported task as the entry. (The C backend refuses in lockstep —
 * program_is_native's is_main_task counts only mod_id 0 — which the
 * codegen-parity suite would surface; the VM side is pinned here.) */
void
test_imported_main_without_local_main_is_not_runnable(void)
{
    write_file(UTIL, "\"\"\"Has a main.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 42\n");
    write_file(MAIN, "\"\"\"App with no main of its own.\"\"\"\n"
                     "from velo_ldr_util import main\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t run_diag = {0};
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main",
                                                         &v, NULL, &run_diag));
    velo_lang_loaded_free(&loaded);
}

/* An imported module's `main` is an ORDINARY, callable task — it is only an
 * entry point in the module nobody can import. A non-main module declares its
 * own `main`, calls it, and the app has the real entry; the imported `main`
 * resolves as a plain task (velo_user_velo_ldr_util___M___main, not the entry
 * wrapper). Asserts the VALUE, so it cannot pass while resolving to the wrong
 * task. */
void
test_imported_module_main_is_a_callable_task(void)
{
    write_file(UTIL, "\"\"\"Has its own main plus a task that calls it.\"\"\"\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 40\n"
                     "task via() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return main() + 2\n");
    write_file(MAIN,
               "\"\"\"App: the real entry; util's main is just a task.\"\"\"\n"
               "from velo_ldr_util import via\n"
               "task main() -> int:\n    \"\"\"d\"\"\"\n    return via()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42,
                            v.as.i); /* app's main -> via -> util's main+2 */
    velo_lang_loaded_free(&loaded);
}

/* `import X` (dotted, #26 slice 2) binds X as a QUALIFIER: its names are
 * reached as `X.member`, never flat. Resolves + runs; asserts the VALUE (not
 * just that it loads), so a wrong resolution cannot pass. */
void
test_dotted_import_resolves(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "const TEN: int = 10\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return velo_ldr_util.twice(velo_ldr_util.TEN)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(20, v.as.i); /* twice(TEN) = 2 * 10 */
    velo_lang_loaded_free(&loaded);
}

/* A dotted import binds NO flat name: a bare call to the module's task must
 * still fail. This is what makes `import math` safe beside your own `sqrt`. */
void
test_dotted_import_is_not_flat_visible(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return twice(5)\n"); /* bare — must NOT resolve */
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    /* Loads (the graph is valid); the bare name fails the type check, which the
     * backend re-runs — so the failure surfaces at run, like an unbound name.
     */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    velo_lang_loaded_free(&loaded);
}

/* `import X` must not share its name with a top-level declaration — `X.member`
 * and a bare `X` would both be spelled `X`. */
void
test_dotted_import_clashes_with_a_declaration(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task velo_ldr_util() -> int:\n    \"\"\"clash\"\"\"\n"
                     "    return 1\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "velo_ldr_util"));
    velo_lang_loaded_free(&loaded);
}

/* `import X as Y` binds Y as the qualifier: `Y.member` resolves to X's
 * declarations, and X stays the real module name (so the symbol is unchanged).
 * Asserts the VALUE, so a wrong resolution cannot pass. */
void
test_dotted_import_alias_resolves(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "const TEN: int = 10\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util as u\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return u.twice(u.TEN)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(20, v.as.i); /* u.twice(u.TEN) = 2 * 10 */
    velo_lang_loaded_free(&loaded);
}

/* The ALIAS is the qualifier, so it — not the module name — is what a top-level
 * declaration may not share. `import velo_ldr_util as u` beside `task u()` is
 * the clash (the module name velo_ldr_util is now free to reuse). */
void
test_dotted_import_alias_clashes_with_declaration(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util as u\n"
                     "task u() -> int:\n    \"\"\"clash\"\"\"\n    return 1\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "'u'"));
    velo_lang_loaded_free(&loaded);
}

/* Two imports binding the SAME qualifier to DIFFERENT modules is ambiguous —
 * `m.who()` would resolve by import order, silently. Rejected. */
void
test_dotted_import_duplicate_alias_is_rejected(void)
{
    write_file(A, "\"\"\"A.\"\"\"\ntask who() -> int:\n    \"\"\"d\"\"\"\n"
                  "    return 1\n");
    write_file(B, "\"\"\"B.\"\"\"\ntask who() -> int:\n    \"\"\"d\"\"\"\n"
                  "    return 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a as m\n"
                     "import velo_ldr_b as m\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return m.who()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "'m'"));
    velo_lang_loaded_free(&loaded);
}

/* `from X import y as z` binds the LOCAL name z to X's decl y; a bare `z`
 * resolves to y (real symbol unchanged). Asserts the VALUE. */
void
test_from_import_alias_resolves(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "const TEN: int = 10\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import twice as dbl, TEN as t\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return dbl(t)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(20, v.as.i); /* dbl(t) = twice(TEN) = 2 * 10 */
    velo_lang_loaded_free(&loaded);
}

/* The import-scope index (velo/lang/ast_imports.h) answers visible_from and
 * reachable_as exactly as the scan of every item: a named, an aliased, a
 * dotted and a wildcard import, asked from every module about every item. */
void
test_import_scope_index_agrees_with_the_scan(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "const TEN: int = 10\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                  "    return n + 1\n");
    write_file(B, "\"\"\"B.\"\"\"\n"
                  "task dec(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                  "    return n - 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import twice as dbl, TEN\n"
                     "import velo_ldr_a as qa\n"
                     "from velo_ldr_b import *\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return dec(qa.inc(dbl(TEN)))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    const velo_ast_node_t *prog = loaded.merged;
    size_t n = prog->items.count;
    size_t nmods = prog->nmod_paths;
    /* [from][item][visible, as its own name, as `dbl`] */
    bool *want = calloc(nmods * n * 3, sizeof *want);
    TEST_ASSERT_NOT_NULL(want);
    size_t main_hits = 0;
    /* Counted, not asserted, inside the scope: a failing assert would leave
     * the index installed for a freed program. */
    size_t mismatches = 0;
    size_t wrong_pins = 0;
    for (int pass = 0; pass < 2; pass++) {
        velo_ast_import_index_t *ix =
            pass == 1 ? velo_ast_import_scope_begin(prog) : NULL;
        TEST_ASSERT_TRUE(pass == 0 || ix != NULL);
        for (size_t m = 0; m < nmods; m++) {
            for (size_t i = 0; i < n; i++) {
                const velo_ast_node_t *d = prog->items.items[i];
                if (d->kind == VELO_AST_IMPORT) {
                    continue;
                }
                bool got[3] = {
                    velo_ast_visible_from(prog, (uint16_t)m, d),
                    velo_ast_reachable_as(prog, (uint16_t)m, d, d->text,
                                          d->text_len),
                    velo_ast_reachable_as(prog, (uint16_t)m, d, "dbl", 3)};
                for (int k = 0; k < 3; k++) {
                    bool *w = &want[(m * n + i) * 3 + k];
                    if (pass == 0) {
                        *w = got[k];
                    } else {
                        mismatches += *w != got[k];
                    }
                }
                /* main (module 0): `dbl` reaches twice and `twice` does
                 * not, TEN and dec are flat, inc is only `qa.inc` */
                static const char *const pinned[] = {"twice", "TEN", "dec",
                                                     "inc"};
                for (int k = 0; pass == 1 && m == 0 && d->mod_id != 0 && k < 4;
                     k++) {
                    if (d->text_len != strlen(pinned[k]) ||
                        memcmp(d->text, pinned[k], d->text_len) != 0) {
                        continue;
                    }
                    wrong_pins += (k == 0) != got[2];
                    wrong_pins += (k == 1 || k == 2) != got[0];
                    main_hits++;
                }
            }
        }
        velo_ast_import_scope_end(ix);
    }
    TEST_ASSERT_EQUAL_size_t_MESSAGE(0, mismatches,
                                     "the index and the scan differ");
    TEST_ASSERT_EQUAL_size_t(0, wrong_pins);
    TEST_ASSERT_EQUAL_size_t(4, main_hits);
    free(want);
    velo_lang_loaded_free(&loaded);
}

/* An aliased import binds ONLY the alias: the decl's real name must NOT resolve
 * flat (that is what lets a local reuse the real name). */
void
test_from_import_alias_hides_real_name(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN,
               "\"\"\"App.\"\"\"\n"
               "from velo_ldr_util import twice as dbl\n"
               "task main() -> int:\n    \"\"\"d\"\"\"\n"
               "    return twice(5)\n"); /* real name — must NOT resolve */
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    velo_lang_loaded_free(&loaded);
}

/* Two same-named structs coexist in one scope when one is aliased — the point
 * of flat aliasing. A local `Point` beside `from X import Point as GPoint`. */
void
test_from_import_alias_coexists_with_local(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Point as GPoint\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    v: int\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    a: Point = Point(5)\n"
                     "    b: GPoint = GPoint(9)\n"
                     "    return a.v + b.x\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(14, v.as.i); /* 5 + 9 */
    velo_lang_loaded_free(&loaded);
}

/* An alias whose local name also names a local declaration of the same kind is
 * ambiguous — a bare use would resolve by scan order. Rejected. */
void
test_from_import_alias_clashes_with_local(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import twice as dbl\n"
                     "task dbl() -> int:\n    \"\"\"clash\"\"\"\n    return 1\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "'dbl'"));
    velo_lang_loaded_free(&loaded);
}

/* Two imports aliasing DIFFERENT decls to the SAME local name is ambiguous.
 * Rejected. */
void
test_from_import_duplicate_alias_rejected(void)
{
    write_file(A, "\"\"\"A.\"\"\"\ntask one() -> int:\n    \"\"\"d\"\"\"\n"
                  "    return 1\n");
    write_file(B, "\"\"\"B.\"\"\"\ntask two() -> int:\n    \"\"\"d\"\"\"\n"
                  "    return 2\n");
    write_file(MAIN,
               "\"\"\"App.\"\"\"\n"
               "from velo_ldr_a import one as f\n"
               "from velo_ldr_b import two as f\n"
               "task main() -> int:\n    \"\"\"d\"\"\"\n    return f()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "'f'"));
    velo_lang_loaded_free(&loaded);
}

/* A flat alias whose local name shadows a dotted-module QUALIFIER is ambiguous
 * — bare `q` would mean the aliased decl, `q.member` the module. Rejected, the
 * same as an unaliased declaration sharing a qualifier's name. */
void
test_from_import_alias_clashes_with_qualifier(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "const GC: int = 5\n");
    write_file(
        A, "\"\"\"A.\"\"\"\nstruct Thing:\n    \"\"\"d\"\"\"\n    v: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "from velo_ldr_a import Thing as velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "velo_ldr_util"));
    velo_lang_loaded_free(&loaded);
}

/* A sum variant named through an import alias is rejected (a variant is matched
 * by lexeme against the struct's REAL name, so an alias would never match). */
void
test_from_import_alias_sum_variant_rejected(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Point as P\n"
                     "struct Q:\n    \"\"\"d\"\"\"\n    w: int\n"
                     "type Shape = P | Q\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    /* The loader merges fine; the sum-variant restriction is the type
     * checker's, which the VM re-runs before compiling — so it surfaces at run.
     */
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_NOT_NULL(strstr(rd.msg, "alias"));
    velo_lang_loaded_free(&loaded);
}

/* A struct pattern naming the MAIN module's own `Point` at an imported sum
 * whose variant is the other module's `Point` can never match: the variant is
 * a different declaration that only shares the spelling (gitea #1218). */
void
test_struct_pattern_same_named_local_struct_at_imported_sum(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n"
                     "struct Other:\n    \"\"\"d\"\"\"\n    y: int\n"
                     "type Shape = Point | Other\n"
                     "task make() -> Shape:\n    \"\"\"d\"\"\"\n"
                     "    return Point(1)\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Shape, make\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    w: int\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    s: Shape = make()\n"
                     "    match s:\n"
                     "        case Point(w):\n            return w\n"
                     "        case _:\n            return 0\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_NOT_NULL(strstr(rd.msg, "can never match"));
    velo_lang_loaded_free(&loaded);
}

/* The same collision through an assignment into the imported sum (gitea
 * #1218): it was accepted silently. */
void
test_same_named_local_struct_assigned_to_imported_sum_rejected(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n"
                     "struct Other:\n    \"\"\"d\"\"\"\n    y: int\n"
                     "type Shape = Point | Other\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Shape\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n    w: str\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    s: Shape = Point(\"hi\")\n"
                     "    return 0\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_NOT_NULL(strstr(rd.msg, "cannot assign"));
    velo_lang_loaded_free(&loaded);
}

/* A minted error union's variant is the imported `m.EA`; `fail EA(1)` names
 * the MAIN module's own `EA`, a different declaration of the same spelling,
 * so it is not in the set (gitea #1580). The set is minted by the signature
 * pass, after the sum variant pass, so only the mint's own stamp identifies
 * the variant on a program's FIRST check, and the VM ran what that check let
 * through. */
static void
write_eu_same_named_local_error(void)
{
    write_file(UTIL, "\"\"\"Errors.\"\"\"\n"
                     "error struct EA:\n    \"\"\"d\"\"\"\n    a: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util as m\n"
                     "error struct EA:\n    \"\"\"d\"\"\"\n    x: int\n"
                     "error struct EB:\n    \"\"\"d\"\"\"\n    b: int\n"
                     "task g() -> int ! m.EA | EB:\n    \"\"\"d\"\"\"\n"
                     "    fail EA(1)\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    match g():\n"
                     "        case m.EA(a):\n            return a\n"
                     "        case EB(b):\n            return b\n"
                     "        case _:\n            return 0\n");
}

void
test_fail_same_named_local_error_into_imported_set_rejected_vm(void)
{
    write_eu_same_named_local_error();
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_NOT_NULL(strstr(rd.msg, "not in this task's error set"));
    velo_lang_loaded_free(&loaded);
}

/* The same program on the C backend, whose own check is the first too. */
void
test_fail_same_named_local_error_into_imported_set_rejected_native(void)
{
    write_eu_same_named_local_error();
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t cd = {0};
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, sink, &cd);
    fclose(sink);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL(strstr(cd.msg, "not in this task's error set"));
}

/* `!` propagation into an error set compares by declaration too: the local
 * `EA` a callee fails with is not the imported `m.EA` of the caller's set. */
void
test_propagate_same_named_local_error_into_imported_set_rejected(void)
{
    write_file(UTIL, "\"\"\"Errors.\"\"\"\n"
                     "error struct EA:\n    \"\"\"d\"\"\"\n    a: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util as m\n"
                     "error struct EA:\n    \"\"\"d\"\"\"\n    x: int\n"
                     "error struct EB:\n    \"\"\"d\"\"\"\n    b: int\n"
                     "task f() -> int ! EA | EB:\n    \"\"\"d\"\"\"\n"
                     "    fail EA(1)\n"
                     "task g() -> int ! m.EA | EB:\n    \"\"\"d\"\"\"\n"
                     "    return f() !\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    match g():\n"
                     "        case m.EA(a):\n            return a\n"
                     "        case EB(b):\n            return b\n"
                     "        case _:\n            return 0\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_NOT_NULL(strstr(rd.msg, "does not include every error"));
    velo_lang_loaded_free(&loaded);
}

/* A dotted struct constructor + type annotation + a dotted enum member (#26
 * slice 2). Asserts the VALUE, so the dotted forms must resolve to the right
 * module's declarations. */
void
test_dotted_import_struct_and_enum(void)
{
    write_file(UTIL, "\"\"\"Shapes.\"\"\"\n"
                     "struct Point:\n    \"\"\"d\"\"\"\n"
                     "    x: int\n    y: int\n"
                     "enum Dir:\n    NORTH\n    EAST\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    p: velo_ldr_util.Point = velo_ldr_util.Point(3, 4)\n"
                     "    mut r: int = p.x + p.y\n"
                     "    d: velo_ldr_util.Dir = velo_ldr_util.Dir.EAST\n"
                     "    if d == velo_ldr_util.Dir.EAST:\n        r = r + 10\n"
                     "    return r\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(17, v.as.i); /* 3+4 + 10 (EAST) */
    velo_lang_loaded_free(&loaded);
}

/* A METHODFUL generic struct is monomorphized by the front end (its body cloned
 * per instantiation), so the clone's `inner: T` / `held(self) -> T` re-resolve
 * the type argument in the CLONE's module — where a cross-module arg is not
 * flat-visible. The monomorphizer attaches the arg's module qualifier so the
 * synthesized annotation round-trips; before the fix this failed as "unknown
 * type 'Point'". Swept across every import form below (#26 follow-up).
 *
 * Form 1: a DOTTED MODULE ALIAS (`import X as Y`) — the arg is `Y.Point`. */
void
test_generic_method_dotted_alias(void)
{
    write_file(UTIL,
               "\"\"\"P.\"\"\"\n"
               "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n    y: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util as u\n"
                     "struct Box[T]:\n    \"\"\"d\"\"\"\n    inner: T\n"
                     "    def held(self) -> T:\n        \"\"\"d\"\"\"\n"
                     "        return self.inner\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    b: Box[u.Point] = Box(u.Point(3, 4))\n"
                     "    p: u.Point = b.held()\n"
                     "    return p.x + p.y\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i); /* held().x + held().y = 3 + 4 */
    velo_lang_loaded_free(&loaded);
}

/* Form 2: a FLAT NAME ALIAS (`from X import P as Q`) — the arg is the LOCAL
 * name `Q`, which no dotted qualifier can reach, so the round-trip must carry
 * the module by ID rather than by re-scanning imports for a qualifier spelling.
 */
void
test_generic_method_from_alias(void)
{
    write_file(UTIL,
               "\"\"\"P.\"\"\"\n"
               "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n    y: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Point as UPoint\n"
                     "struct Box[T]:\n    \"\"\"d\"\"\"\n    inner: T\n"
                     "    def held(self) -> T:\n        \"\"\"d\"\"\"\n"
                     "        return self.inner\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    b: Box[UPoint] = Box(UPoint(3, 4))\n"
                     "    p: UPoint = b.held()\n"
                     "    return p.x + p.y\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* Form 3: a TWO-ARGUMENT generic at args from TWO DIFFERENT modules —
 * `Pair[a.Point, b.Point]`. Exercises both type-argument slots (a struct keeps
 * arg 0 in `elem` and arg 1 in `key`), each needing its OWN module qualifier.
 */
void
test_generic_method_two_arg_cross_module(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n    y: int\n");
    write_file(
        B, "\"\"\"B.\"\"\"\n"
           "struct Point:\n    \"\"\"d\"\"\"\n    r: int\n    theta: int\n");
    write_file(
        MAIN,
        "\"\"\"App.\"\"\"\n"
        "import velo_ldr_a\n"
        "import velo_ldr_b\n"
        "struct Pair[A, B]:\n    \"\"\"d\"\"\"\n    first: A\n    second: B\n"
        "    def firstv(self) -> A:\n        \"\"\"d\"\"\"\n"
        "        return self.first\n"
        "    def secondv(self) -> B:\n        \"\"\"d\"\"\"\n"
        "        return self.second\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    pr: Pair[velo_ldr_a.Point, velo_ldr_b.Point] = "
        "Pair(velo_ldr_a.Point(1, 2), velo_ldr_b.Point(10, 20))\n"
        "    pa: velo_ldr_a.Point = pr.firstv()\n"
        "    pb: velo_ldr_b.Point = pr.secondv()\n"
        "    return pa.x + pa.y + pb.r + pb.theta\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(33, v.as.i); /* 1 + 2 + 10 + 20 */
    velo_lang_loaded_free(&loaded);
}

/* `@typeof(x)` of a CROSS-MODULE struct value shares the exact round-trip root:
 * it rewrites to the annotation spelling the type, which must carry the module
 * or fail "unknown type 'Point'" on re-resolution. The same type_to_annotation
 * fix repairs it, so pin it here too. */
void
test_typeof_cross_module_roundtrips(void)
{
    write_file(UTIL,
               "\"\"\"P.\"\"\"\n"
               "struct Point:\n    \"\"\"d\"\"\"\n    x: int\n    y: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    p: velo_ldr_util.Point = velo_ldr_util.Point(3, 4)\n"
                     "    q: @typeof(p) = velo_ldr_util.Point(5, 6)\n"
                     "    return q.x + q.y\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    /* The RECORDING checker is where `@typeof(p)` folds to its annotation and
     * that annotation is RE-RESOLVED — the exact step that failed "unknown type
     * 'Point'" without the module qualifier. run_vm's own compile does not
     * re-resolve the folded node, so it alone would pass even unqualified; this
     * is what gives the round-trip teeth (it is also how the real driver
     * checks). */
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &tdiag, &types),
        tdiag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(11,
                            v.as.i); /* @typeof(p) resolves to Point: 5 + 6 */
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A built-in type name is RESERVED: a type declared like a built-in (here a
 * module's `struct List`) is a type error, so `x: List` can never be ambiguous
 * between the builtin and the declaration. It loads/merges fine — the check is
 * the type checker's — but velo_lang_typecheck_types rejects it. */
void
test_reserved_builtin_name_rejected(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct List:\n    \"\"\"d\"\"\"\n    head: int\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import List\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    xs: List = List(7)\n"
                     "    return xs.head\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t tdiag = {0};
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &tdiag, &types);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc,
                                      "struct List must be rejected");
    TEST_ASSERT_NOT_NULL(strstr(tdiag.msg, "shadows a built-in type"));
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A PRIVATE (`_name`) declaration is reachable from its OWN module as always: a
 * public task wrapping a private helper runs (#27). */
void
test_private_own_module_runs(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task _twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n"
                     "task quad(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return _twice(_twice(n))\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return velo_ldr_util.quad(3)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(12, v.as.i); /* quad(3) = _twice(_twice(3)) */
    velo_lang_loaded_free(&loaded);
}

/* Flat-importing a private name is a LOAD error (`from X import _secret`), with
 * its own "private" message rather than "has no" (the name IS declared). Covers
 * the aliased form too, since the item text is the real name (#27). */
void
test_private_flat_import_rejected(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task _secret(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import _secret\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return _secret(5)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "private"));
    velo_lang_loaded_free(&loaded);
}

/* `from X import _secret as s` is rejected too — the item's real name is
 * private, so the alias cannot smuggle it in (#27). */
void
test_private_alias_import_rejected(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task _secret(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import _secret as s\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return s(5)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "private"));
    velo_lang_loaded_free(&loaded);
}

/* Dotted access to a private name (`X._secret(…)`) is a checker error — the
 * load graph is valid, but the type check (which the VM re-runs) rejects it
 * (#27). */
void
test_private_dotted_access_rejected(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task _secret(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return velo_ldr_util._secret(5)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_NOT_NULL(strstr(rd.msg, "private"));
    velo_lang_loaded_free(&loaded);
}

/* `from X import *` does NOT bring in a private name — a bare reference fails
 * to resolve (the wildcard silently skips it, Python's behaviour) (#27). */
void
test_private_wildcard_skips(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task _secret(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n"
                     "task pub(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import *\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return _secret(5)\n"); /* not brought in by * */
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    velo_lang_loaded_free(&loaded);
}

/* A dotted PROTOCOL as a type annotation (`d: mod.Drawable`): dispatch resolves
 * off the protocol decl (module-qualified), so it works like a flat protocol
 * (#26 dotted protocol). */
void
test_dotted_import_protocol(void)
{
    write_file(UTIL, "\"\"\"Shapes.\"\"\"\n"
                     "protocol Drawable:\n    def area(self) -> int\n"
                     "struct Square:\n    \"\"\"d\"\"\"\n    side: int\n"
                     "    def area(self) -> int:\n        \"\"\"d\"\"\"\n"
                     "        return self.side * self.side\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task describe(d: velo_ldr_util.Drawable) -> int:\n"
                     "    \"\"\"d\"\"\"\n    return d.area()\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return describe(velo_ldr_util.Square(5))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(25, v.as.i); /* Square(5).area() via protocol */
    velo_lang_loaded_free(&loaded);
}

/* A const imported by `from m import len` shadows the builtin at a bare call
 * as a same-module const does: the module is another file, the rule is not. */
void
test_imported_const_shadows_builtin_call(void)
{
    write_file(UTIL, "\"\"\"Consts.\"\"\"\n"
                     "const len: int = 3\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import len\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return len(\"ab\")\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, diag.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "'len' is not a function"),
                                 diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A const against a task or a struct of one name across a flat import is the
 * same refusal as within a module, whichever side declares which. */
static void
assert_flat_import_refused(const char *util_src, const char *main_src)
{
    write_file(UTIL, util_src);
    write_file(MAIN, main_src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_load_file(MAIN, &loaded, &diag);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, "loaded");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "rename"), diag.msg);
}

void
test_const_against_imported_task_or_struct_refused(void)
{
    assert_flat_import_refused(
        "\"\"\"U.\"\"\"\ntask f() -> int:\n    \"\"\"d\"\"\"\n    return 1\n",
        "\"\"\"A.\"\"\"\nfrom velo_ldr_util import f\nconst f: int = 4\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return f\n");
    assert_flat_import_refused(
        "\"\"\"U.\"\"\"\nconst k: int = 3\n",
        "\"\"\"A.\"\"\"\nfrom velo_ldr_util import k\n"
        "task k() -> int:\n    \"\"\"d\"\"\"\n    return 1\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return 0\n");
    assert_flat_import_refused(
        "\"\"\"U.\"\"\"\nstruct K:\n    \"\"\"d\"\"\"\n    a: int\n",
        "\"\"\"A.\"\"\"\nfrom velo_ldr_util import K\nconst K: int = 4\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    return K\n");
}

/* A const of one module and a task of the same spelling in ANOTHER module are
 * two names: only a same-module pair is refused. */
void
test_const_and_task_of_one_name_in_two_modules(void)
{
    write_file(UTIL, "\"\"\"Consts.\"\"\"\n"
                     "const x: int = 3\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task x() -> int:\n    \"\"\"d\"\"\"\n    return 4\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return x() + velo_ldr_util.x\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A dotted SUM type as an annotation (`s: mod.Shape`): resolves off the sum
 * decl. Its variant structs are flat-imported so the `match` can name them (a
 * dotted struct PATTERN is a further follow-up). Membership holds because the
 * variant's real name matches the sum's variant lexeme (#26 dotted sum). */
void
test_dotted_import_sum(void)
{
    write_file(UTIL, "\"\"\"Shapes.\"\"\"\n"
                     "struct Square:\n    \"\"\"d\"\"\"\n    side: int\n"
                     "struct Circle:\n    \"\"\"d\"\"\"\n    r: int\n"
                     "type Shape = Square | Circle\n");
    write_file(MAIN,
               "\"\"\"App.\"\"\"\n"
               "import velo_ldr_util\n"
               "from velo_ldr_util import Square, Circle\n"
               "task measure(s: velo_ldr_util.Shape) -> int:\n"
               "    \"\"\"d\"\"\"\n    match s:\n"
               "        case Square(side):\n            return side\n"
               "        case Circle(r):\n            return r\n    return 0\n"
               "task main() -> int:\n    \"\"\"d\"\"\"\n"
               "    return measure(Square(5)) + measure(Circle(3))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(8, v.as.i); /* 5 + 3 */
    velo_lang_loaded_free(&loaded);
}

/* A dotted sum matched with DOTTED struct PATTERNS (`case mod.Square(x):`) —
 * the variant structs need not be flat-imported. The pattern's module resolves
 * the variant by module id in the checker and both backends (#26 dotted
 * pattern). */
void
test_dotted_import_sum_pattern(void)
{
    write_file(UTIL, "\"\"\"Shapes.\"\"\"\n"
                     "struct Square:\n    \"\"\"d\"\"\"\n    side: int\n"
                     "struct Circle:\n    \"\"\"d\"\"\"\n    r: int\n"
                     "type Shape = Square | Circle\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task measure(s: velo_ldr_util.Shape) -> int:\n"
                     "    \"\"\"d\"\"\"\n    match s:\n"
                     "        case velo_ldr_util.Square(side):\n"
                     "            return side\n"
                     "        case velo_ldr_util.Circle(r):\n"
                     "            return r\n    return 0\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return measure(velo_ldr_util.Square(5)) + "
                     "measure(velo_ldr_util.Circle(3))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(8, v.as.i); /* 5 + 3 */
    velo_lang_loaded_free(&loaded);
}

/* A dotted module function used as a bare VALUE (`g(X.f)`) — a first-class
 * function value across a module boundary. It mints a capture-less closure over
 * the module task (module_fn_lookup gives the slot), the value twin of a bare
 * task-as-value. Passed to `apply` and called, it returns 41. (#26
 * module-function-as-value follow-up.) */
void
test_dotted_import_function_value_runs(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task apply(f: (int) -> int, x: int) -> int:\n"
                     "    \"\"\"d\"\"\"\n    return f(x)\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return apply(velo_ldr_util.inc, 40)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    TEST_ASSERT_EQUAL_INT64(41, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* `X.member` where the module has no such member is a clear error. */
void
test_dotted_import_unknown_member(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return velo_ldr_util.missing(1)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t rd = {0};
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &rd));
    velo_lang_loaded_free(&loaded);
}

void
test_parse_error_in_imported_module_names_the_file(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task broken(n: int) ->\n    \"\"\"d\"\"\"\n"); /* bad */
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import broken\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    /* The diagnostic names the *imported* file, not the entry. */
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, UTIL));
    velo_lang_loaded_free(&loaded);
}

void
test_unimported_helper_name_is_mine_to_declare(void)
{
    /* THE MOTIVATING CASE of #26, and this test used to pin the bug: an
     * imported module's OTHER task (not named in the import) is out of scope —
     * test_import_scope_hides_unimported_names pins that — and it no longer
     * occupies the SYMBOL space either. `helper` is unreachable from MAIN, so
     * MAIN declares its own and means its own.
     *
     * This was the "known limitation of visibility-without-mangling": scope
     * hid the name, but the flat symbol space still reserved it, so importing
     * a module for ANY name cost you every name it declared. The C symbols now
     * carry the declaring module (velo_user_velo_ldr_util___helper), so two
     * modules may both declare `helper` and neither is displaced.
     *
     * Asserts the VALUE, not just that it loads: `n * 3` is MINE and `n` is the
     * module's, so 15 is reachable only if the call resolved to my helper.
     * Loading successfully would prove nothing about WHICH helper won. */
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n"
                     "task helper(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task helper(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 3\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return helper(5)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(15, v.as.i); /* mine (n*3), not the module's (n) */
    velo_lang_loaded_free(&loaded);
}

/* A name you DECLARE and a name you IMPORT is a collision, and an error — there
 * is no precedence rule, because the six scoped lookups in the checker each
 * return the first VISIBLE match and are sound only while at most one can be.
 * Rejecting keeps that invariant; "own module wins" would make two visible and
 * let merge order pick. The error names both sites, and `import as` (a later
 * slice) is the escape hatch that makes this comfortable rather than strict. */
void
test_declared_and_imported_name_collides(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task helper(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import helper\n"
                     "task helper(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 3\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return helper(5)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    /* Names BOTH sites: the name, and the module it also came from. */
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "helper"));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "velo_ldr_util"));
    velo_lang_loaded_free(&loaded);
}

/* The SAME NAME imported from TWO modules, declaring neither.
 *
 * The collision rule is about what a module can SEE, not about who declared
 * what — and its first version missed exactly that, because it anchored on a
 * module declaring one of the two names. Here main declares nothing: two `pick`
 * are visible and the FIRST won, silently, by merge order. That is the "looks
 * right while resting on nothing" the whole rule exists to refuse, and it was
 * REJECTED before per-module namespacing (as "defined in more than one
 * module"), so it was a regression, not a gap.
 *
 * The message names BOTH modules, because neither name is main's to rename —
 * the fix is on the imports. */
void
test_same_name_imported_from_two_modules(void)
{
    write_file(UTIL, "\"\"\"One.\"\"\"\n"
                     "task pick() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    write_file(A, "\"\"\"Two.\"\"\"\n"
                  "task pick() -> int:\n    \"\"\"d\"\"\"\n    return 99\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import pick\n"
                     "from velo_ldr_a import pick\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pick()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "pick"));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "velo_ldr_util"));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "velo_ldr_a"));
    velo_lang_loaded_free(&loaded);
}

/* Two modules each declaring a generic TASK `pick`, both instantiated at the
 * same type, each call reaching ITS OWN module's clone (gitea #588).
 *
 * This test used to lock the shape in as REJECTED: both clones minted
 * `pick___G___int`, and relaxing the (global) uniqueness check was MEASURED to
 * miscompile — `velo_ast_visible_from` exempts every `mono_clone` from scope,
 * so a by-name walk could not tell the two apart and took the first. The
 * check is still global; what changed is the NAME: a clone of a non-main
 * generic carries its declaring module's qualifier (typecheck_decl.c's
 * mono_base_name), so the two are distinct names and nothing has to tell
 * them apart. The two picks return DIFFERENT parameters, so a wrong-clone
 * call is a wrong answer: use_a(7) is the module's pick(7, 107) = 7, main's
 * pick(1, 2) = 2 -> 2007 (taking either clone for both gives 7107 or 1107).
 * The native twin is test_codegen_same_named_generics_across_modules. */
void
test_two_modules_same_generic_task_instantiation_is_distinct(void)
{
    write_file(UTIL, "\"\"\"liba.\"\"\"\n"
                     "task pick[T](a: T, b: T) -> T:\n    \"\"\"d\"\"\"\n"
                     "    return a\n"
                     "task use_a(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pick(n, n + 100)\n");
    write_file(MAIN, "\"\"\"App with its OWN generic pick, also at int.\"\"\"\n"
                     "from velo_ldr_util import use_a\n"
                     "task pick[T](a: T, b: T) -> T:\n    \"\"\"d\"\"\"\n"
                     "    return b\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return use_a(7) + pick(1, 2) * 1000\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t run_diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &run_diag),
        run_diag.msg);
    TEST_ASSERT_EQUAL_INT64(2007, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* …and the same two modules, importing only ONE of them, still WORKS.
 *
 * The guard against the rule above over-reaching: two modules declaring one
 * name is the whole point of per-module namespaces, and stays legal as long as
 * no module can see both. Asserts the VALUE, so it cannot pass while resolving
 * to the wrong `pick`. */
void
test_same_name_in_two_modules_importing_one_is_fine(void)
{
    write_file(UTIL, "\"\"\"One.\"\"\"\n"
                     "task pick() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    write_file(A, "\"\"\"Two.\"\"\"\n"
                  "task pick() -> int:\n    \"\"\"d\"\"\"\n    return 99\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_a import pick\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pick()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(99, v.as.i); /* a's, not util's */
    velo_lang_loaded_free(&loaded);
}

/* The wildcard arm: `import *` does not list what it brings, so it is exactly
 * the import whose collisions a reader cannot see. Silence would be the wrong
 * answer, so it errors too — and the message must say how to fix it, because
 * unlike the explicit case the source gives no clue which name clashed. */
void
test_star_import_collides_and_says_how_to_fix(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task helper(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import *\n"
                     "task helper(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 3\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return helper(5)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    /* Actionable: it must name the module to import from, and the `*`. */
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "helper"));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "velo_ldr_util"));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "*"));
    velo_lang_loaded_free(&loaded);
}

/* A `@deprecated` MODULE (the attribute above its docstring) warns its
 * IMPORTERS — once, at the `from … import`, which is where the dependency is
 * declared. Its tasks do NOT each warn at their call sites: the fact is stated
 * where it is actionable. */
void
test_deprecated_module_warns_at_import(void)
{
    write_file(UTIL, "@deprecated[\"use velo_ldr_new\"]\n"
                     "\"\"\"Old helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(inc(40))\n"); /* two calls, one warning */

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_load_file_diags(MAIN, &loaded, &diags, &diag));

    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING, diags.items[0].severity);
    TEST_ASSERT_EQUAL_STRING(
        "module 'velo_ldr_util' is deprecated: use velo_ldr_new",
        diags.items[0].msg);
    TEST_ASSERT_EQUAL_UINT32(2, diags.items[0].line); /* the import line */

    /* The check adds nothing further: the two calls to `inc` do not warn. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, NULL, &diags, NULL, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    velo_lang_diag_list_destroy(&diags);

    /* …and it still runs. */
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* The `@` ACTIONS fire EXACTLY ONCE on the multi-file path, and each is
 * attributed to the file it was written in.
 *
 * This pins the invariant the whole design rests on: an action fires as its
 * file is READ (here, in the loader), and `merge_program` copies each module's
 * DECLARATIONS — never its actions — into the merged program, which is why the
 * type check's own action pass then finds nothing to fire on the merged AST.
 * Make the merge carry `actions` across (a one-line change that would look
 * symmetric with the `metas` line beside it) and the entry file's action fires
 * twice. Nothing else in the suite would notice: the system tests only check
 * that the expected line is PRESENT. */
void
test_actions_fire_once_per_file(void)
{
    write_file(UTIL, "\"\"\"Old helpers.\"\"\"\n"
                     "@compile_warning(\"velo_ldr_util is unmaintained\")\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "@compile_note(\"revisit this\")\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(41)\n");

    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));

    /* Both fired, in read order: the entry file first, then the module it
     * imports. The imported module's warning names ITS file; the entry's note
     * carries no path (it IS the file being compiled). */
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_NOTE, diags.items[0].severity);
    TEST_ASSERT_EQUAL_STRING("revisit this", diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(MAIN, diags.items[0].path);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_WARNING, diags.items[1].severity);
    TEST_ASSERT_EQUAL_STRING("velo_ldr_util is unmaintained",
                             diags.items[1].msg);
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[1].path);

    /* THE POINT: the type check runs the action pass too, over the merged
     * program — and adds nothing, because the merge carried no actions. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, NULL, &diags, NULL, NULL));
    TEST_ASSERT_EQUAL_size_t(2, diags.count);
    velo_lang_diag_list_destroy(&diags);

    /* …and it still runs. */
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* An `@compile_error` in an IMPORTED module fails the load, naming that
 * module's file — and is reported ONCE. (The action pass raises the error on
 * the eval_diag channel and lets the loader enter it into the list, which is
 * what keeps the two error channels from both recording it.) */
void
test_action_error_in_imported_module(void)
{
    write_file(UTIL, "\"\"\"Old helpers.\"\"\"\n"
                     "@compile_error(\"velo_ldr_util was removed in 2.0\")\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(41)\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_load_file_diags(MAIN, &loaded, &diags, &diag));

    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_EQUAL_STRING("velo_ldr_util was removed in 2.0",
                             diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[0].path);
    TEST_ASSERT_EQUAL_UINT32(2, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
}

/* A deprecated module deprecates the tasks it EXPORTS: each records it in its
 * own velo_task_info_t, so the runtime self-description agrees with the
 * compile-time fact. The importing module's own tasks are untouched. */
void
test_deprecated_module_marks_its_tasks(void)
{
    write_file(UTIL, "@deprecated[\"use velo_ldr_new\"]\n"
                     "\"\"\"Old helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(41)\n");

    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(loaded.merged, &program, NULL));

    bool saw_inc = false;
    bool saw_main = false;
    for (size_t i = 0; i < program.count; i++) {
        const velo_task_info_t *info = velo_lang_program_task_info(&program, i);
        if (strcmp(info->name, "inc") == 0) {
            saw_inc = true;
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, info->stability);
            TEST_ASSERT_EQUAL_STRING("use velo_ldr_new", info->deprecated_msg);
        } else if (strcmp(info->name, "main") == 0) {
            saw_main = true; /* its own module is not deprecated */
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_UNSPECIFIED, info->stability);
            TEST_ASSERT_NULL(info->deprecated_msg);
        }
    }
    TEST_ASSERT_TRUE(saw_inc);
    TEST_ASSERT_TRUE(saw_main);
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A struct's METHODS are tagged with their origin module too — they are
 * TASK_DECL nodes, and without that they fall back to the MAIN module's
 * provenance (the merged program's), which is not where they were written. So
 * an imported struct's method inherits ITS module's @author and its
 * deprecation. */
void
test_imported_struct_method_provenance(void)
{
    write_file(UTIL, "@deprecated[\"use velo_ldr_new\"]\n"
                     "\"\"\"Old helpers.\n@author Alice\"\"\"\n"
                     "struct Box:\n"
                     "    v: int\n\n"
                     "    def get(self) -> int:\n"
                     "        \"\"\"The value.\"\"\"\n"
                     "        return self.v\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Box\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    b: Box = Box(42)\n"
                     "    return b.get()\n");

    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(loaded.merged, &program, NULL));

    bool saw_get = false;
    for (size_t i = 0; i < program.count; i++) {
        const velo_task_info_t *info = velo_lang_program_task_info(&program, i);
        if (strcmp(info->name, "get") == 0) {
            saw_get = true;
            /* ITS module's author — not the entry module's (which has none). */
            TEST_ASSERT_EQUAL_STRING("Alice", info->author);
            /* …and ITS module's deprecation. */
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, info->stability);
            TEST_ASSERT_EQUAL_STRING("use velo_ldr_new", info->deprecated_msg);
        } else if (strcmp(info->name, "main") == 0) {
            TEST_ASSERT_NULL(info->author);
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_UNSPECIFIED, info->stability);
        }
    }
    TEST_ASSERT_TRUE(saw_get);
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* An enum's METHODS (gitea #68) are TASK_DECL nodes too, so like a struct's
 * they must be tagged with their origin module in the loader. Without that,
 * the method's signature annotation (here the module-local enum type `Color`)
 * resolves against the MAIN module and the method loses ITS module's @author
 * and deprecation. This is the enum twin of
 * test_imported_struct_method_provenance, and pins the loader's ENUM_DECL
 * provenance arm — which nothing single-module can exercise (mod_id == 0
 * either way). */
void
test_imported_enum_method_provenance(void)
{
    write_file(UTIL, "@deprecated[\"use velo_ldr_new\"]\n"
                     "\"\"\"Old palette.\n@author Alice\"\"\"\n"
                     "enum Color:\n"
                     "    RED = 0\n"
                     "    GREEN = 1\n\n"
                     "    def next(self) -> Color:\n"
                     "        \"\"\"The next colour.\"\"\"\n"
                     "        if self == Color.RED:\n"
                     "            return Color.GREEN\n"
                     "        return Color.RED\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Color\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    c: Color = Color.RED\n"
                     "    return int(c.next())\n");

    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(loaded.merged, &program, NULL));

    bool saw_next = false;
    for (size_t i = 0; i < program.count; i++) {
        const velo_task_info_t *info = velo_lang_program_task_info(&program, i);
        if (strcmp(info->name, "next") == 0) {
            saw_next = true;
            /* ITS module's author — not the entry module's (which has none). */
            TEST_ASSERT_EQUAL_STRING("Alice", info->author);
            /* …and ITS module's deprecation. */
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_DEPRECATED, info->stability);
            TEST_ASSERT_EQUAL_STRING("use velo_ldr_new", info->deprecated_msg);
        } else if (strcmp(info->name, "main") == 0) {
            TEST_ASSERT_NULL(info->author);
            TEST_ASSERT_EQUAL_INT(VELO_STABILITY_UNSPECIFIED, info->stability);
        }
    }
    TEST_ASSERT_TRUE(saw_next);
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A deprecated module imported by an IMPORTED module: the warning belongs to
 * the file the import is written in, not to the entry file. A merged program
 * has one AST but several sources, so each diagnostic carries the file it is
 * really in.
 */
void
test_transitive_import_warning_names_its_own_file(void)
{
    write_file(B, "@deprecated[\"use velo_ldr_new\"]\n"
                  "\"\"\"B: deprecated.\"\"\"\n"
                  "task bb() -> int:\n    \"\"\"d\"\"\"\n    return 11\n");
    write_file(A, "\"\"\"A.\"\"\"\n" /* the import is HERE, at line 2 */
                  "from velo_ldr_b import bb\n"
                  "task aa() -> int:\n    \"\"\"d\"\"\"\n    return bb()\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_a import aa\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return aa()\n");

    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_STRING("module 'velo_ldr_b' is deprecated: use "
                             "velo_ldr_new",
                             diags.items[0].msg);
    /* The import is in A, at line 2 — NOT in the entry file. */
    TEST_ASSERT_NOT_NULL(diags.items[0].path);
    TEST_ASSERT_EQUAL_STRING(A, diags.items[0].path);
    TEST_ASSERT_EQUAL_UINT32(2, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

/* An imported module's own attributes are validated as it is read — the merged
 * program carries only the MAIN module's, so without that a bogus attribute in
 * an imported module would never be seen by anyone. */
/* `@abi` IN AN IMPORTED MODULE IS AN ERROR, and the main module's is not.
 *
 * Both directions, because the refusal only earns its place if the legal case
 * still works. `merge_program` borrows the MAIN module's `metas` and nothing
 * else, so an imported module's `@abi` reaches no backend and moves no symbol:
 * without this it would be a file asking for a prefix, getting the default, and
 * nothing anywhere saying why. That silent-no-op shape is the one this project
 * pays for most, so the loader — the only pass that can tell an imported module
 * from the entry one — names it. */
void
test_abi_in_imported_module_is_refused(void)
{
    write_file(UTIL,
               "@abi[prefix=\"utilns\"]\n"
               "\"\"\"Helpers that try to name the unit's symbols.\"\"\"\n"
               "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
               "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(41)\n");

    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diags.items[0].msg, "belongs in the module being compiled"),
        diags.items[0].msg);
    /* Attributed to the IMPORTED file, not the entry one — the whole reason
     * this diagnostic can only be raised here. */
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[0].path);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);

    /* THE OTHER DIRECTION: the same attribute on the MAIN module loads and
     * runs. Without this the refusal above would pass just as happily against
     * a loader that refused `@abi` everywhere. */
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "@abi[prefix=\"appns\"]\n"
                     "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(41)\n");
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
}

void
test_bad_attribute_in_imported_module(void)
{
    write_file(UTIL, "@bogus\n"
                     "\"\"\"Old helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return inc(41)\n");

    /* Through the LIST: the file is a field, so the message stays clean. */
    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_SEVERITY_ERROR, diags.items[0].severity);
    TEST_ASSERT_EQUAL_STRING("unknown attribute '@bogus'", diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[0].path);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);

    /* Through the eval diag ALONE: it has no path field, so the file can only
     * be learned from the message — and there it is composed in. */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, UTIL));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "unknown attribute '@bogus'"));
    velo_lang_loaded_free(&loaded);
}

/* An imported module's `@compile_assert` reaches the CHECKER: an assert's
 * condition needs the type environment, which exists only for the merged
 * program — so the merge CARRIES the checked actions (unlike the diagnostic
 * actions, which fired per file as each was read, and which carrying would
 * fire twice). A holding assert is invisible; a failing one rejects the
 * program with its message, verbatim. */
void
test_compile_assert_in_imported_module(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct Rec:\n    id: int\n\n"
                     "@compile_assert(@has_field(Rec, \"id\"), \"Rec lost its "
                     "id\")\n\n"
                     "task get_id(r: Rec) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return r.id\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import Rec, get_id\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return get_id(Rec(42))\n");

    /* The holding assert: the load and the check both pass, and the program
     * runs. */
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);

    /* The failing assert: the LOAD still succeeds (the condition cannot fold
     * before the merged program exists), and the CHECK rejects with the
     * author's message. */
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "struct Rec:\n    seq: int\n\n"
                     "@compile_assert(@has_field(Rec, \"id\"), \"Rec lost its "
                     "id\")\n\n"
                     "task get_id(r: Rec) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return r.seq\n");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_diags(loaded.merged, NULL, &diags, NULL, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_STRING("Rec lost its id", diags.items[0].msg);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

/* A load error is reported ONCE, with the failing file named ONCE. The loader
 * used to compose the path into the message text while the renderer printed a
 * path of its own, so a multi-file error came out as
 * `velo: <entry>:2:1: error: <imported>: …` — the file twice, and a long path
 * ate the 160-byte message. The file is now a field of the diagnostic. */
void
test_load_error_names_the_file_once(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task broken(n: int) ->\n    \"\"\"d\"\"\"\n"); /* bad */
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import broken\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");

    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    /* The failing file is the IMPORTED one, carried as a field… */
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[0].path);
    /* …and NOT smuggled into the message. */
    TEST_ASSERT_NULL(strstr(diags.items[0].msg, UTIL));
    TEST_ASSERT_NULL(strstr(diags.items[0].msg, ".velo"));

    /* Rendered, the path appears exactly once — even though the reporter is
     * given the ENTRY file's path, which the diagnostic's own overrides. */
    const char *rendered = "velo_ldr_render.txt";
    FILE *f = fopen(rendered, "w+");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(1, velo_lang_diag_report(&diags, NULL, MAIN, f));
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    char buf[512] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    remove(rendered);

    const char *first = strstr(buf, UTIL);
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NULL(strstr(first + 1, UTIL)); /* named once, not twice */
    TEST_ASSERT_NULL(strstr(buf, MAIN)); /* and it is not the entry file */

    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

/* Every load error names the file it is really IN — which is not always the
 * entry file, and not always the *imported* one either: a fault in an import
 * STATEMENT belongs to the module that wrote it. */
void
test_load_errors_name_the_right_file(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;

    /* An unreadable module: the resolved CHILD path, not the entry's. */
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_STRING("cannot read module", diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[0].path);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);

    /* A module with no docstring: the module that lacks it. */
    write_file(UTIL, "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_STRING("a module requires a docstring (a string literal "
                             "at the top of the file)",
                             diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(UTIL, diags.items[0].path);
    TEST_ASSERT_EQUAL_UINT32(1, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);

    /* A name the module does not export: the fault is in the IMPORT statement,
     * so it belongs to the file that wrote it — the importer, not the import.
     */
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import nope\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_STRING("module 'velo_ldr_util' has no 'nope'",
                             diags.items[0].msg);
    TEST_ASSERT_EQUAL_STRING(MAIN, diags.items[0].path);
    TEST_ASSERT_EQUAL_UINT32(2, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

/* A name defined by two modules: the diagnostic's position and its file must
 * agree — both come from the REDEFINITION, which is whichever declaration the
 * merge reaches second. That is load order, so it is the IMPORTED module, not
 * the importer that shadowed it. (The only site keyed on the merge loop's file
 * index rather than the file being read, so a mis-index would silently name the
 * wrong module.) */
void
test_duplicate_name_in_one_module_names_the_redeclaration(void)
{
    /* The case the old message LIED about, and the one it fired on most: two
     * `task twice` in ONE file. It said "'twice' is defined in more than one
     * module" — with one module in play — and, because it named the SECOND
     * declaration in merge order, an imported library merged after your code
     * got the blame for a collision your code caused. It is per-module now
     * (#26), so both are unambiguously this file's and the position is the
     * redeclaration: the one to delete. */
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task inc(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n + 1\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import inc\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n"
                     "task twice(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n    return 1\n");

    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        velo_lang_load_file_diags(MAIN, &loaded, &diags, NULL));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    /* Says THIS module, and points at the first declaration's line (3). */
    TEST_ASSERT_EQUAL_STRING(
        "'twice' is already declared in this module, at line 3",
        diags.items[0].msg);
    /* MAIN's file, and the REDECLARATION's line (6) — not the library's. */
    TEST_ASSERT_EQUAL_STRING(MAIN, diags.items[0].path);
    TEST_ASSERT_EQUAL_UINT32(6, diags.items[0].line);
    velo_lang_diag_list_destroy(&diags);
    velo_lang_loaded_free(&loaded);
}

/* ========================================================================== */
/* Import visibility: the import list is a SCOPE, not a spelling check */
/* ========================================================================== */

/* A module declaring one of EVERY shape the language has. The point is the
 * TYPES that cross the boundary: an importer's scope must not be imposed on a
 * declaration it merely touches. Annotations resolve LAZILY, at the use site —
 * a field's type, a method's signature, a `@derive`d body, a `@compile_assert`
 * condition — so each is re-read under whatever module is current when the
 * importer reaches it, and each must resolve in the module that WROTE it.
 *
 * This fixture exists because the suite had no cross-module case with any shape
 * in it: every earlier one is a flat `int` task, which is why a checker that
 * broke structs, methods, generics, @derive, sums and actions across a module
 * boundary kept the whole suite green. */
#define TYPED_LIB                                                              \
    "\"\"\"Every shape.\n@author Velo\"\"\"\n"                                 \
    "@compile_assert(@has_field(Inner, \"v\"), \"Inner needs v\")\n"           \
    "enum Color:\n    RED\n    GREEN\n"                                        \
    "struct Inner:\n    v: int\n"                                              \
    "struct Outer:\n    i: Inner\n    tag: Color\n"                            \
    "protocol Shape:\n    def area(self) -> int\n"                             \
    "struct Square:\n    side: int\n"                                          \
    "    def area(self) -> int:\n        \"\"\"d\"\"\"\n"                      \
    "        return self.side * self.side\n"                                   \
    "struct Circle:\n    r: int\n"                                             \
    "struct Rect:\n    w: int\n"                                               \
    "type Figure = Circle | Rect\n"                                            \
    "@derive[str, eq]\n"                                                       \
    "struct Point:\n    x: int\n    y: int\n"                                  \
    "struct Box[T]:\n    item: T\n"                                            \
    "    def get(self) -> T:\n        \"\"\"d\"\"\"\n        return "          \
    "self.item\n"                                                              \
    "task make() -> Outer:\n    \"\"\"d\"\"\"\n"                               \
    "    return Outer(Inner(41), Color.GREEN)\n"                               \
    "task ident[T](x: T) -> T:\n    \"\"\"d\"\"\"\n    return x\n"             \
    "task boxed(n: int) -> Box[int]:\n    \"\"\"d\"\"\"\n    return Box(n)\n"  \
    "task shape_area(s: Shape) -> int:\n    \"\"\"d\"\"\"\n    return "        \
    "s.area()\n"                                                               \
    "task a_square() -> Square:\n    \"\"\"d\"\"\"\n    return Square(5)\n"    \
    "task a_point() -> Point:\n    \"\"\"d\"\"\"\n    return Point(1, 2)\n"    \
    "task a_figure() -> Figure:\n    \"\"\"d\"\"\"\n    return Circle(3)\n"    \
    "task numbers() -> List[int]:\n    \"\"\"d\"\"\"\n    return [1, 2, 3]\n"  \
    "task lookup() -> Dict[str, int]:\n    \"\"\"d\"\"\"\n    return {\"a\": " \
    "7}\n"                                                                     \
    "task uniques() -> Set[int]:\n    \"\"\"d\"\"\"\n    return {1, 2}\n"      \
    "task pair() -> Tuple[int, int]:\n    \"\"\"d\"\"\"\n    return (3, 4)\n"  \
    "task apply(f: (int) -> int, n: int) -> int:\n    \"\"\"d\"\"\"\n"         \
    "    return f(n)\n" /* A protocol SIGNATURE and a DEFAULT expression both  \
                           name a private type, and both are re-read at the    \
                           importer's call site — the two lazy paths that a  \
                           struct field's and a method's do not cover. */      \
    "protocol Producer:\n    def produce(self) -> Inner\n"                     \
    "struct Maker:\n    seed: int\n"                                           \
    "    def produce(self) -> Inner:\n        \"\"\"d\"\"\"\n"                 \
    "        return Inner(self.seed)\n"                                        \
    "task via_protocol(p: Producer) -> int:\n    \"\"\"d\"\"\"\n"              \
    "    return p.produce().v\n"                                               \
    "task a_maker() -> Maker:\n    \"\"\"d\"\"\"\n    return Maker(1)\n"       \
    "task withdef(p: Inner = Inner(1)) -> int:\n    \"\"\"d\"\"\"\n"           \
    "    return p.v\n" /* A LAMBDA body is written here and must resolve here  \
                          — the VM compiles it through a sub-compiler that   \
                          once defaulted to main's scope. And a method WITH A  \
                          PARAMETER naming a private type: every other method  \
                          here takes only self, which hid a whole parameter    \
                          path. */                                             \
    "task priv_helper(n: int) -> int:\n    \"\"\"d\"\"\"\n    return n\n"      \
    "task via_lambda(n: int) -> int:\n    \"\"\"d\"\"\"\n"                     \
    "    f: (int) -> int = lambda x: priv_helper(x)\n"                         \
    "    return f(n)\n"                                                        \
    "struct Holder:\n    n: int\n"                                             \
    "    def scale(self, k: Inner) -> int:\n        \"\"\"d\"\"\"\n"           \
    "        return self.n * k.v\n"                                            \
    "task a_holder() -> Holder:\n    \"\"\"d\"\"\"\n    return Holder(1)\n"

/* The importer names ONLY what it imports, and reaches everything else through
 * inference — so every type it never wrote must still resolve, in the module
 * that did. 41+1+1+25+1+3+6+3+2+1+1+1+41 = 127. */
#define TYPED_APP                                                                   \
    "\"\"\"App.\"\"\"\n"                                                            \
    "from velo_ldr_util import make, ident, boxed, shape_area, a_square\n"          \
    "from velo_ldr_util import a_point, a_figure, numbers, lookup, uniques\n"       \
    "from velo_ldr_util import pair, apply, Circle, Rect\n"                         \
    "from velo_ldr_util import via_protocol, a_maker, withdef\n"                    \
    "from velo_ldr_util import via_lambda, a_holder, Holder\n"                      \
    "task double(n: int) -> int:\n    \"\"\"d\"\"\"\n    return n * 2\n"            \
    "task main() -> int:\n    \"\"\"d\"\"\"\n"                                      \
    "    o = make()\n"         /* struct w/ struct+enum fields */                   \
    "    n1: int = o.i.v\n"    /* field types, lazily resolved */                   \
    "    n2: int = ident(1)\n" /* generic task                 */                   \
    "    b = boxed(1)\n"       /* generic struct               */                   \
    "    n3: int = b.get()\n"  /* its method's return type     */                   \
    "    n4: int = shape_area(a_square())\n" /* protocol param + a method */        \
    "    p = a_point()\n" /* a @derive'd struct           */                        \
    "    n5: int = p.x\n"                                                           \
    "    f = a_figure()\n" /* a sum-typed value            */                       \
    "    mut n6: int = 0\n"                                                         \
    "    match f:\n"                                                                \
    "        case Circle(r):\n            n6 = r\n"                                 \
    "        case Rect(w):\n            n6 = w\n"                                   \
    "    n7: int = len(numbers()) + len(lookup()) + len(uniques())\n"               \
    "    t = pair()\n"                                                              \
    "    n8: int = t[0]\n"                                                          \
    "    n9: int = apply(double, 1)\n"                                              \
    "    n10: int = via_protocol(a_maker())\n" /* protocol sig -> private   */      \
    "    n11: int = withdef()\n"               /* default expr -> private   */      \
    "    n12: int = via_lambda(1)\n" /* a lambda's own scope      */ /* @has_method \
                                                                        must        \
                                                                        ANSWER      \
                                                                        (false      \
                                                                        —         \
                                                                        scale       \
                                                                        takes       \
                                                                        an          \
                                                                        Inner,      \
                                                                        not an      \
                                                                        int),       \
                                                                        not         \
                                                                        demand      \
                                                                        the         \
                                                                        asker       \
                                                                        import      \
                                                                        the         \
                                                                        private     \
                                                                        type        \
                                                                        the         \
                                                                        method      \
                                                                        names.      \
                                                                      */            \
    "    @if @has_method(Holder, \"scale\", (int) -> int):\n"                       \
    "        return 0\n"                                                            \
    "    n13: int = a_holder().scale(make().i)\n" /* method PARAM -> private        \
                                                   */                               \
    "    return n1 + n2 + n3 + n4 + n5 + n6 + n7 + n8 + n9 + n10 + n11 + n12 "      \
    "+ n13\n"

void
test_import_scope_is_type_complete(void)
{
    write_file(UTIL, TYPED_LIB);
    write_file(MAIN, TYPED_APP);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &tdiag, &types),
        tdiag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(127, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* The same shapes, reached from a module that imported NONE of them: each is
 * out of scope, and none may be named. The counterpart to the above — together
 * they say the boundary is a scope, not a wall. */
void
test_import_scope_hides_every_shape(void)
{
    write_file(UTIL, TYPED_LIB);
    static const char *const hidden[] = {
        "    o: Outer = make()\n    return o.i.v\n", /* a struct        */
        "    return shape_area(a_square())\n",       /* a task          */
        "    c: Color = Color.RED\n    return 0\n",  /* an enum         */
        "    s: Shape = a_square()\n    return 0\n", /* a protocol      */
        "    f: Figure = a_figure()\n    return 0\n" /* a sum type      */
    };
    for (size_t i = 0; i < sizeof(hidden) / sizeof(hidden[0]); i++) {
        char src[512];
        snprintf(src, sizeof(src),
                 "\"\"\"App.\"\"\"\n"
                 "from velo_ldr_util import make\n" /* and nothing else */
                 "task main() -> int:\n    \"\"\"d\"\"\"\n%s",
                 hidden[i]);
        write_file(MAIN, src);
        velo_lang_loaded_t loaded;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lang_load_file(MAIN, &loaded, NULL));
        velo_lang_typeinfo_t *types = NULL;
        /* Rejected — as a NAME error for a task, a TYPE error for a type. */
        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            VELO_SUCCESS,
            velo_lang_typecheck_types(loaded.merged, NULL, &types),
            "an unimported shape must not be nameable");
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }
}

/* The point of the whole thing: a name the importer did not import is not
 * reachable, even though the merge carries it. */
void
test_import_scope_hides_unimported_names(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task pub(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return priv(n) + 1\n"
                     "task priv(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import pub\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return priv(20)\n"); /* never imported */
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_NAME,
        velo_lang_typecheck_types(loaded.merged, &tdiag, &types),
        "an unimported name must not resolve");
    /* And it says so as a SCOPE problem, not as a typo. */
    TEST_ASSERT_NOT_NULL(strstr(tdiag.msg, "not imported"));
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* The other half, and the reason visibility cannot be done by pruning the
 * merge: the module's OWN call to that helper must still resolve. */
void
test_import_scope_keeps_intra_module_calls(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task pub(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return priv(n) + 1\n"
                     "task priv(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import pub\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pub(20)\n");
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(41, v.as.i); /* priv(20) + 1, from inside pub */
    velo_lang_loaded_free(&loaded);
}

/* `import *` means every name of that module — an EMPTY import list is
 * import-all, not import-nothing. */
void
test_star_import_sees_everything(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task pub(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n\n"
                     "task other(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return n * 2\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import *\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return other(21)\n"); /* not named, but `*` */
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* Imports are not transitive: MAIN imports A, A imports B, and B's names are in
 * the merged program — but MAIN never imported B, so it cannot name them. */
void
test_import_is_not_transitive(void)
{
    write_file(B, "\"\"\"B.\"\"\"\n"
                  "task deep(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                  "    return n + 1\n");
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "from velo_ldr_b import deep\n"
                  "task mid(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                  "    return deep(n)\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_a import mid\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return deep(41)\n"); /* A's import, not MAIN's */
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_NAME,
        velo_lang_typecheck_types(loaded.merged, NULL, &types),
        "an import must not be transitive");
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A generic in an imported module, used only INSIDE that module, must still
 * specialize: the uninstantiated-generic rejection walks every declaration and
 * demands each be called at a concrete type, and the recording of those calls
 * has to keep working across a module boundary it can no longer see through. */
void
test_import_scope_allows_module_internal_generic(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task ident[T](x: T) -> T:\n    \"\"\"d\"\"\"\n"
                     "    return x\n"
                     "task pub(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return ident(n)\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import pub\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pub(42)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* The BACKENDS must scope names exactly as the checker does. The VM re-resolves
 * names rather than reading the checker's recorded call kind, so an unfiltered
 * lookup there would find an out-of-scope module task and call IT where the
 * checker resolved the native builtin — a divergence, and a silent one whenever
 * the two agree numerically. Here they deliberately do not: the module's `abs`
 * answers 99, the real one answers 4. */
void
test_unimported_module_task_does_not_shadow_a_builtin_in_the_vm(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task abs(x: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    return 99\n"
                     "task pub() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return 0\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import pub\n" /* abs NOT imported */
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return abs(-4) + pub()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        4, v.as.i,
        "the VM must resolve an out-of-scope name as the checker "
        "did — 99 means it called the module's abs");
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* ========================================================================== */
/* The standard library (embedded modules) */
/* ========================================================================== */

/* `math` has no file: its source is embedded in the binary, so it resolves
 * wherever the importing file happens to live. sqrt is an @extern binding, so
 * this also pins that a standard module's FFI survives the merge. */
void
test_stdlib_module_resolves_without_a_file(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from math import sqrt\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return int(sqrt(1764.0))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
#ifdef VELO_LANG_HAVE_FFI
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
#endif
    velo_lang_loaded_free(&loaded);
}

/* A name the standard module does not declare is still an error — the module
 * went through the ordinary import-validation path, not a special case. */
void
test_stdlib_missing_imported_name(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from math import no_such_function\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return 0\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "no_such_function"));
}

/* A task from a standard module inherits ITS module's provenance, not the entry
 * file's — the embedded module is merged like any other. */
void
test_stdlib_task_inherits_its_module_provenance(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from math import sqrt\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return 0\n");
    velo_lang_loaded_t loaded;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, NULL));
    velo_lang_program_t program;
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(loaded.merged, &program, NULL));
    /* sqrt came from the math module, so it inherits ITS @author, not main's.
     */
    bool saw_sqrt = false;
    for (size_t i = 0; i < program.count; i++) {
        const velo_task_info_t *info = velo_lang_program_task_info(&program, i);
        if (strcmp(info->name, "sqrt") == 0) {
            saw_sqrt = true;
            TEST_ASSERT_EQUAL_STRING("Velo", info->author);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw_sqrt, "math's sqrt must survive the merge");
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A `const` is exportable, which is the whole reason it exists: before it, a
 * module could export a task/struct/protocol/enum/type and NOTHING else, so a
 * constant had to be a compiler builtin (which is why `pi` was one). Both
 * halves matter here — that an imported const carries its value across the
 * merge, and that an unimported one is still out of scope like any other name.
 *
 * The MULTIPLE consts are deliberate: the merge sizes items[] with one
 * whitelist and fills it with another, so a kind named in only one under-sizes
 * the array by a slot PER CONST — any const overflows it, and even one write
 * lands outside the chunk. Five is not the threshold, it is the margin: it
 * makes the corruption unmissable rather than a single stray pointer write.
 * That is how this was found — as a segfault a whole phase later, in the VM's
 * compile pass, with nothing pointing at the loader. */
void
test_const_is_importable(void)
{
    write_file(UTIL, "\"\"\"Constants.\"\"\"\n"
                     "const LIMIT: int = 100\n"
                     "const RATIO: float = 2.5\n"
                     "const LABEL: str = \"velo\"\n"
                     "const DEBUG: bool = False\n"
                     "const FLOOR: int = -7\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import LIMIT, FLOOR\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return LIMIT + FLOOR\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64_MESSAGE(93, v.as.i, "an imported const's value");
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* And an unimported const is out of scope — with a diagnostic that names the
 * fix rather than reading as a typo, the same courtesy a task already gets. */
void
test_unimported_const_is_not_in_scope(void)
{
    write_file(UTIL, "\"\"\"Constants.\"\"\"\n"
                     "const LIMIT: int = 100\n"
                     "const SECRET: int = 42\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import LIMIT\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return SECRET\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        velo_lang_typecheck_types(loaded.merged, &tdiag, &types));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tdiag.msg, "not imported"), tdiag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* An import list is a SCOPE, so a name `math` declares but this program never
 * imported is simply not in reach — `from math import hypot` does not bring
 * sqrt along. There is no builtin sqrt to fall back to any more (libm IS the
 * math module now), so the rule has teeth it did not have before: this used to
 * silently re-point a bare sqrt() from the native onto the FFI path, and is now
 * an error naming the fix. */
void
test_unimported_stdlib_name_is_not_in_scope(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from math import hypot\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return int(sqrt(1764.0))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_NAME,
        velo_lang_typecheck_types(loaded.merged, &tdiag, &types),
        "an unimported math.sqrt must not be callable");
    /* And the message must send the reader to the import list rather than to
     * hunt for a typo in a name that is spelled right. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tdiag.msg, "not imported"), tdiag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* The fork this epic retired, pinned shut: `math` and the native builtin table
 * must declare DISJOINT names. While sqrt/floor/… were both a native row and a
 * math binding, which one a bare sqrt() meant depended on whether something
 * upstream had imported math — the two agree numerically, so nothing ever
 * failed. A name landing in both tables again would restore exactly that silent
 * fork, so assert no math declaration collides with a builtin. */
void
test_stdlib_math_declares_no_builtin_name(void)
{
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from math import hypot\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return int(hypot(3.0, 4.0))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    /* The merge keeps every module's declarations, so math's are all here;
     * main's own (mod_id 0) are the ones to skip. */
    size_t checked = 0;
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || d->mod_id == 0) {
            continue;
        }
        char msg[128];
        (void)snprintf(msg, sizeof msg,
                       "math's '%.*s' is ALSO a native builtin — the retired "
                       "math fork is back",
                       (int)d->text_len, d->text);
        TEST_ASSERT_TRUE_MESSAGE(
            velo_lang_native_find(d->text, d->text_len) < 0, msg);
        checked++;
    }
    TEST_ASSERT_TRUE_MESSAGE(checked > 0,
                             "math declared nothing — bad fixture");
    velo_lang_loaded_free(&loaded);
}

/* A standard module's name is RESERVED: a local math.velo does not shadow it
 * (the opposite of Python's rule — see resolve_module). Without this the
 * embedded module would be silently replaceable by a stray file. */
void
test_local_file_does_not_shadow_a_stdlib_module(void)
{
    write_file(IMPOSTOR, "\"\"\"Impostor.\"\"\"\n"
                         "task sqrt(x: float) -> float:\n"
                         "    \"\"\"Wrong on purpose.\"\"\"\n"
                         "    return 1.0\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from math import sqrt\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return int(sqrt(1764.0))\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    /* Which module won, asked WITHOUT calling anything: the real math declares
     * hypot and the impostor declares only sqrt, so hypot's presence proves the
     * embedded module was the one loaded. Running sqrt would prove it too, but
     * only on an FFI build — and the reserved-name rule is not an FFI feature,
     * so it must be pinned on every build. */
    bool saw_hypot = false;
    for (size_t i = 0; i < loaded.merged->items.count; i++) {
        const velo_ast_node_t *d = loaded.merged->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 5 &&
            memcmp(d->text, "hypot", 5) == 0) {
            saw_hypot = true;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(saw_hypot,
                             "a local math.velo must not shadow stdlib math");
    velo_lang_loaded_free(&loaded);
}

/* Error-model review S9: two modules may each declare an `error struct E` —
 * DISTINCT decls with distinct runtime tags. The `!` superset rule compares
 * (name, module), so propagating the util module's E into a task whose set
 * holds MAIN's E must be rejected (a lexeme-only match accepted it, and the
 * caller's match would then never fire). */
void
test_cross_module_same_named_error_structs_stay_distinct(void)
{
    write_file(UTIL, "\"\"\"Util.\"\"\"\n"
                     "error struct E:\n    code: int\n\n"
                     "task fetch(n: int) -> int ! E:\n    \"\"\"d\"\"\"\n"
                     "    if n < 0:\n        fail E(1)\n"
                     "    return n\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_util import fetch\n\n"
                     "error struct E:\n    code: int\n\n"
                     "task caller(n: int) -> int ! E:\n    \"\"\"d\"\"\"\n"
                     "    m: int = fetch(n) !\n"
                     "    return m\n\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return 1\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_load_file(MAIN, &loaded, &diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_types(loaded.merged, NULL, &types));
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #578: a `!` propagating an IMPORTED module's error union
 * (`! util.A | util.B`) in a module that declares its OWN `A` / `B`. The VM
 * used to resolve the union's variants by NAME in the caller's scope, so it
 * tag-tested against MAIN's `A` / `B`, matched neither, and handed the error
 * object on as the int result (a pointer printed as an int). The variants
 * now ride the checker's stamp. Natively the `!` on a dotted call declines,
 * so this is a VM-only pin, with an ABSOLUTE expectation: g(-1) propagates
 * util.A(7) -> 7, g(0) util.B("zero") -> len 4, g(5) is 5 + 1 = 6. */
void
test_imported_error_union_variants_ignore_local_shadows(void)
{
    write_file(UTIL, "\"\"\"Util.\"\"\"\n"
                     "error struct A:\n    code: int\n\n"
                     "error struct B:\n    msg: str\n\n"
                     "task f(n: int) -> int ! A | B:\n    \"\"\"d\"\"\"\n"
                     "    if n < 0:\n        fail A(7)\n"
                     "    if n == 0:\n        fail B(\"zero\")\n"
                     "    return n\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n\n"
                     "error struct A:\n    code: int\n\n"
                     "error struct B:\n    code: int\n\n"
                     "task g(n: int) -> int ! velo_ldr_util.A | "
                     "velo_ldr_util.B:\n    \"\"\"d\"\"\"\n"
                     "    return velo_ldr_util.f(n) ! + 1\n\n"
                     "task pick(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                     "    match g(n):\n"
                     "        case velo_ldr_util.A(c):\n"
                     "            return c\n"
                     "        case velo_ldr_util.B(m):\n"
                     "            return len(m)\n"
                     "        case v:\n"
                     "            return v\n\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return pick(-1) * 100 + pick(0) * 10 + pick(5)\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(746, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* A MULTI-ARGUMENT bracket after a DOTTED module member — `m.rep[int, 5](1)` —
 * is not supported in T1 (gitea #49), and the point of the pin is the MESSAGE.
 *
 * Without its own arm the call falls through to the function-value path, whose
 * diagnostic is "generic task 'rep' cannot be used as a value; call it, or
 * wrap it in a non-generic task" — advice to write exactly what the programmer
 * already wrote. Only a multi-module program can reach the shape, so the pin
 * lives here rather than in the lang-case corpus. */
void
test_dotted_const_generic_instantiation_is_refused(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "task rep[T, N: int](x: T) -> T:\n"
                     "    \"\"\"Ignores N.\"\"\"\n"
                     "    return x\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_util\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    return velo_ldr_util.rep[int, 5](1)\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_eval_diag_t tdiag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_typecheck(loaded.merged, &tdiag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(tdiag.msg, "an explicit generic instantiation must name the "
                          "task directly: write 'from velo_ldr_util import "
                          "rep'"),
        tdiag.msg);
    velo_lang_loaded_free(&loaded);
}

/* gitea #44 slice 3: TWO MODULES MAY EACH DECLARE A `Pos`, and each `.of`
 * must test ITS OWN predicate.
 *
 * `<Refine>.of(v)` is a call of a task the checker synthesizes into the merged
 * program, and a DERIVED task is reachable from every module by its flat name
 * (velo_ast_reachable_as — a refinement imported from elsewhere has to be
 * constructible where it is used, and no import list can carry a minted
 * lexeme). So the minted name carries the DECLARING module's id. Without it
 * the two modules mint one symbol, the second mint is skipped as "already
 * present", and `b.Pos.of` silently runs a's predicate — a wrong ANSWER, with
 * both backends agreeing on it.
 *
 * Only a multi-module program can see this, which is why the pin lives here
 * and not in the lang-case corpus. Both arms are asserted: 5 satisfies a's
 * `> 0` and not b's `< 0`, so a correct run is 1 + 20 and the collision is
 * 1 + 2. */
void
test_load_refine_of_is_per_module(void)
{
    write_file(A, "\"\"\"A.\"\"\"\ntype Pos = int where self > 0\n");
    write_file(B, "\"\"\"B.\"\"\"\ntype Pos = int where self < 0\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "import velo_ldr_b\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    mut total: int = 0\n"
                     "    match velo_ldr_a.Pos.of(5):\n"
                     "        case RefineError(name, code):\n"
                     "            total = total + 10\n"
                     "        case p:\n"
                     "            total = total + 1\n"
                     "    match velo_ldr_b.Pos.of(5):\n"
                     "        case RefineError(name, code):\n"
                     "            total = total + 20\n"
                     "        case q:\n"
                     "            total = total + 2\n"
                     "    return total\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #44 slice 4b: TWO MODULES MAY EACH DECLARE A `Range`, and each
 * construction must test ITS OWN invariant.
 *
 * The twin of test_load_refine_of_is_per_module above, and it holds the same
 * property one family over: a checked constructor is a task the checker
 * synthesizes into the MERGED program and marks derived, so it is reachable
 * from every module by its flat name — which means the minted lexeme has to
 * carry the DECLARING module's id or the two modules mint one symbol, the
 * second mint is skipped as "already present", and `b.Range(...)` silently
 * runs a's predicate. A wrong ANSWER, with both backends agreeing on it.
 *
 * Only a multi-module program can see this, which is why it lives here and
 * not in the lang-case corpus. Both arms are asserted, with RUNTIME arguments
 * so neither construction folds: (1, 5) satisfies a's `lo <= hi` and not b's
 * `lo >= hi`, so a correct run is 1 + 20 and the collision is 1 + 2. */
void
test_load_invariant_ctor_is_per_module(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "struct Range:\n"
                  "    lo: int\n"
                  "    hi: int\n"
                  "    where self.lo <= self.hi\n");
    write_file(B, "\"\"\"B.\"\"\"\n"
                  "struct Range:\n"
                  "    lo: int\n"
                  "    hi: int\n"
                  "    where self.lo >= self.hi\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "import velo_ldr_b\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    mut total: int = 0\n"
                     "    mut lo: int = 1\n"
                     "    match velo_ldr_a.Range(lo, 5):\n"
                     "        case RefineError(name, code):\n"
                     "            total = total + 10\n"
                     "        case p:\n"
                     "            total = total + 1\n"
                     "    match velo_ldr_b.Range(lo, 5):\n"
                     "        case RefineError(name, code):\n"
                     "            total = total + 20\n"
                     "        case q:\n"
                     "            total = total + 2\n"
                     "    return total\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #44 slice 4c: A DERIVED PAIR CONVERTS ACROSS A MODULE BOUNDARY.
 *
 * The DOTTED spelling (`shapes.Ordered(s)`) reaches an arm the flat one never
 * does: the callee is an ATTR, so the rewrite has to orphan its base subtree
 * into the program's expansion pool before turning the node into an IDENT.
 * That arm worked and leaked nothing, and was pinned by nothing — only a
 * multi-module program can reach it, which is why it lives here.
 *
 * TYPE-COMPLETE, not a flat-int fixture: the module declares the pair AND a
 * task taking the derived type, so the value that comes back out of the
 * conversion has to satisfy a real `Ordered` slot in the OTHER module. Both
 * directions are exercised and the answer is absolute — 10 + 2. */
void
test_load_invariant_conversion_is_dotted(void)
{
    write_file(A, "\"\"\"A module declaring a derived pair.\"\"\"\n"
                  "struct Span:\n"
                  "    lo: int\n"
                  "    hi: int\n"
                  "\n"
                  "struct Ordered = Span where self.lo <= self.hi\n"
                  "    \"\"\"A Span whose bounds are in order.\"\"\"\n"
                  "\n"
                  "task width(o: Ordered) -> int:\n"
                  "    \"\"\"d\"\"\"\n"
                  "    return o.hi - o.lo\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    s: velo_ldr_a.Span = velo_ldr_a.Span(2, 12)\n"
                     "    match velo_ldr_a.Ordered(s):\n"
                     "        case RefineError(name, code):\n"
                     "            return 0 - 1\n"
                     "        case o:\n"
                     "            back: velo_ldr_a.Span = velo_ldr_a.Span(o)\n"
                     "            return velo_ldr_a.width(o) + back.lo\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(12, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #44 slice 4b: AN INVARIANT STRUCT'S NAME COLLIDES INSIDE ITS OWN
 * MODULE, and nowhere else.
 *
 * The rule asks declared_kind_of_except, whose rows were FLAT across the
 * merged program when the invariant caller was first written. Two defects came
 * out of that, and both are here because only a multi-module program can show
 * either:
 *
 *   - ORDER DEPENDENCE. The struct row called struct_lookup_any, which returns
 *     the FIRST match — so when that match was the asker itself the row
 *     answered NULL and the OTHER module's `Range` was never seen. Measured:
 *     `import a` then `import b` was rejected and `import b` then `import a`
 *     compiled, for one program written two ways. Both orders are asserted, so
 *     a rule that is right for one and wrong for the other still fails here.
 *
 *   - A CROSS-MODULE PAIR REJECTED AT ALL. An invariant `struct Range` in main
 *     beside an imported `enum Range` was refused while the identical program
 *     with a plain struct compiled — a rule contradicting the module namespace
 *     rule (#26), and visible only as an inconsistency between two programs.
 *
 * The same-module collisions the rule is FOR are pinned in the lang-case
 * corpus (invariant_name_collides_with_*); this is only about scope. */
void
test_load_invariant_name_collides_only_in_its_module(void)
{
    static const char plain[] = "\"\"\"A.\"\"\"\n"
                                "struct Range:\n"
                                "    lo: int\n"
                                "    hi: int\n";
    static const char inv[] = "\"\"\"B.\"\"\"\n"
                              "struct Range:\n"
                              "    lo: int\n"
                              "    hi: int\n"
                              "    where self.lo <= self.hi\n";
    static const char *const orders[2] = {
        "\"\"\"App.\"\"\"\n"
        "import velo_ldr_a\n"
        "import velo_ldr_b\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    return 0\n",
        "\"\"\"App.\"\"\"\n"
        "import velo_ldr_b\n"
        "import velo_ldr_a\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    return 0\n",
    };
    for (int i = 0; i < 2; i++) {
        write_file(A, plain);
        write_file(B, inv);
        write_file(MAIN, orders[i]);
        velo_lang_loaded_t loaded;
        velo_lang_eval_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
        velo_lang_typeinfo_t *types = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            velo_lang_typecheck_types(loaded.merged, &diag, &types), diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }

    /* ...and an invariant struct in MAIN beside a same-named enum in an
     * import. The plain-struct twin of this program has always compiled, so
     * the assertion is that adding a `where` does not change whether an
     * unrelated module's name is in the way. */
    write_file(A, "\"\"\"A.\"\"\"\nenum Range:\n    RED\n    BLUE\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "struct Range:\n"
                     "    lo: int\n"
                     "    hi: int\n"
                     "    where self.lo <= self.hi\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    mut lo: int = 1\n"
                     "    match Range(lo, 5):\n"
                     "        case RefineError(name, code):\n"
                     "            return 0 - 1\n"
                     "        case r:\n"
                     "            return r.hi\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #44 slice 3: A PRIVATE REFINEMENT IS NOT CONSTRUCTIBLE from another
 * module, and only the DOTTED spelling can reach that rule.
 *
 * A bare `_Priv.of(v)` never resolves at all — velo_ast_reachable_as filters a
 * leading-underscore name out of every importer's scope. The dotted form goes
 * through module_member_refine, which is a by-module-id lookup with no
 * privacy test of its own, so check_refine_of_call's branch is the ONLY thing
 * standing between an importer and another module's private type. Without a
 * test, a later refactor drops that branch in silence — there is no other
 * `type _X` anywhere in the corpus. */
void
test_load_private_refine_of_is_refused(void)
{
    write_file(A, "\"\"\"A.\"\"\"\ntype _Priv = int where self > 0\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    match velo_ldr_a._Priv.of(5):\n"
                     "        case RefineError(name, code):\n"
                     "            return 1\n"
                     "        case p:\n"
                     "            return p\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        velo_lang_typecheck_types(loaded.merged, &diag, &types));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "'_Priv' is private"),
                                 diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* TWO MODULES MAY EACH DERIVE A `Color`, and each `str()` must render ITS OWN
 * members.
 *
 * `@derive[name]` synthesizes a hidden `<Enum>___I___name<mod>` task and
 * rewrites `str(v)` to call it. That task is `derived`, so it is reachable
 * from every module by its FLAT name — and without the module id in that name
 * the two modules minted ONE symbol: the second synthesis found the first in
 * the signature table, returned "already there", and both modules' `str()`
 * resolved to one task. The program then failed to compile with "argument 'v'
 * of 'Color___I___name' expects Color, got Color", a message naming one type
 * twice because the two Colors are different declarations.
 *
 * The same defect as the refinement constructor's (test_load_refine_of_is_
 * per_module) and older than it; found while fixing that one. Only a
 * multi-module program can see either.
 *
 * len("GREEN") + len("PINK") = 9. The lengths differ across the two enums on
 * purpose: were both calls to resolve to module a's task, `PINK` (ordinal 1)
 * would render as a's `GREEN` and the total would be 10 — so this fails on a
 * WRONG ANSWER too, not only on the compile error the collision happens to
 * produce today. */
void
test_load_derived_enum_name_is_per_module(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "@derive[name]\n"
                  "enum Color:\n"
                  "    RED\n"
                  "    GREEN\n");
    write_file(B, "\"\"\"B.\"\"\"\n"
                  "@derive[name]\n"
                  "enum Color:\n"
                  "    BLUE\n"
                  "    PINK\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "import velo_ldr_b\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    a: velo_ldr_a.Color = velo_ldr_a.Color.GREEN\n"
                     "    b: velo_ldr_b.Color = velo_ldr_b.Color.PINK\n"
                     "    return len(str(a)) + len(str(b))\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A DIAGNOSTIC ABOUT AN IMPORTED MODULE NAMES THAT MODULE'S FILE.
 *
 * A merged program has ONE AST and several sources, so a line and column alone
 * are not a location. Every checker diagnostic used to be attributed to the
 * MAIN file while carrying the imported file's line and column — a wrong path
 * AND a plausible-looking wrong line, which sends a reader to a real line of
 * the wrong file rather than to something obviously broken. (Found while
 * spiking gitea #44 slice 4; the loader's own diagnostics always got this
 * right, which is what showed the mechanism was already there.)
 *
 * Both halves are asserted: the imported file's path, and that the line is the
 * one in THAT file. The two modules are deliberately different lengths so the
 * line cannot coincide — with the bug, `lib`'s line 7 was reported against a
 * `main` that has only five. */
void
test_load_diagnostic_names_the_imported_file(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "\n"
                  "\n"
                  "\n"
                  "\n"
                  "task helper() -> int:\n"
                  "    \"\"\"d\"\"\"\n"
                  "    s: str = \"x\"\n"
                  "    return s\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "from velo_ldr_a import helper\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    return helper()\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);

    velo_lang_diag_list_t diags = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, &diag, &diags, NULL, &types));
    /* The error really is in the list (the front end reports through it), and
     * it is the one we planted. */
    bool saw = false;
    for (size_t i = 0; i < diags.count; i++) {
        if (diags.items[i].severity != VELO_LANG_SEVERITY_ERROR) {
            continue;
        }
        saw = true;
        TEST_ASSERT_NOT_NULL_MESSAGE(diags.items[i].path,
                                     "a diagnostic in an imported module "
                                     "must carry that module's path");
        TEST_ASSERT_EQUAL_STRING(A, diags.items[i].path);
        TEST_ASSERT_EQUAL_UINT32(9, diags.items[i].line);
    }
    TEST_ASSERT_TRUE_MESSAGE(saw, "expected the planted type error");

    velo_lang_diag_list_destroy(&diags);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A fallible spawn's handle that nothing reads, in an imported module, is
 * reported against that module's file (the check runs after every body). */
void
test_unread_spawn_handle_names_the_imported_file(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "error struct E:\n"
                  "    \"\"\"e\"\"\"\n"
                  "    msg: str\n"
                  "task f() -> int ! E:\n"
                  "    \"\"\"f\"\"\"\n"
                  "    return 1\n"
                  "task run() -> int:\n"
                  "    \"\"\"r\"\"\"\n"
                  "    with Domain() as d:\n"
                  "        u = spawn f() inside d\n"
                  "    return 0\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    return 0\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_diag_list_t diags = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, &diag, &diags, NULL, &types));
    bool saw = false;
    for (size_t i = 0; i < diags.count; i++) {
        if (diags.items[i].severity != VELO_LANG_SEVERITY_ERROR) {
            continue;
        }
        saw = true;
        TEST_ASSERT_NOT_NULL(diags.items[i].path);
        TEST_ASSERT_EQUAL_STRING(A, diags.items[i].path);
        TEST_ASSERT_EQUAL_UINT32(11, diags.items[i].line);
    }
    TEST_ASSERT_TRUE_MESSAGE(saw, "expected the unread-handle error");
    velo_lang_diag_list_destroy(&diags);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* THE OTHER HALF: a diagnostic from a TOP-LEVEL PASS, which is covered by the
 * failing node's own `mod_id` rather than by `cur_mod`.
 *
 * The two terms cover disjoint classes and each is the SOLE coverage for its
 * own. `cur_mod` covers a body — the loader stamps declarations, not the nodes
 * inside one. The node covers the top-level loops (Pass 0's builtin-name check,
 * the sum loop's arity check, Pass 1's task/struct collision, the
 * uninstantiated-generic sweep), which run with `cur_mod` back at 0 and report
 * on a stamped declaration.
 *
 * A reviewer found the node term completely unpinned: deleting it left
 * test_lang_loader 79/79 and the middle tier 98/98 green while four real
 * diagnostics regressed to the main file. A one-variant sum is the cheapest
 * shape that reaches such a loop. Its line is again far past main's length, so
 * the two files cannot coincide. */
void
test_load_declaration_diagnostic_names_the_imported_file(void)
{
    write_file(A, "\"\"\"A.\"\"\"\n"
                  "\n"
                  "\n"
                  "\n"
                  "\n"
                  "\n"
                  "struct P:\n"
                  "    x: int\n"
                  "\n"
                  "type Lonely = P\n");
    write_file(MAIN, "\"\"\"App.\"\"\"\n"
                     "import velo_ldr_a\n"
                     "task main() -> int:\n"
                     "    \"\"\"Entry.\"\"\"\n"
                     "    return 0\n");

    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);

    velo_lang_diag_list_t diags = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, &diag, &diags, NULL, &types));
    bool saw = false;
    for (size_t i = 0; i < diags.count; i++) {
        if (diags.items[i].severity != VELO_LANG_SEVERITY_ERROR) {
            continue;
        }
        saw = true;
        TEST_ASSERT_NOT_NULL_MESSAGE(diags.items[i].path,
                                     "a declaration-level diagnostic in an "
                                     "imported module must carry its path");
        TEST_ASSERT_EQUAL_STRING(A, diags.items[i].path);
        TEST_ASSERT_EQUAL_UINT32(10, diags.items[i].line);
    }
    TEST_ASSERT_TRUE_MESSAGE(saw, "expected the planted sum error");

    velo_lang_diag_list_destroy(&diags);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #1385: load MAIN and type-check the merged program; the checker's
 * status, its message copied to @p msg. */
static int
check_merged_frozen(char *msg, size_t cap)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    int rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    snprintf(msg, cap, "%s", diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* gitea #1385: a method's borrow summary is computed for every module. Its
 * return type `Pair` resolves only in ITS module; the result holds `v`, so
 * mutating it mutates the caller's immutable `xs`. Refused wherever the
 * caller lives: the main module, or one the main module imports. */
void
test_frozen_borrow_summary_of_an_imported_method(void)
{
    static const char *const body =
        "task t(xs: List[int]) -> int:\n    \"\"\"d\"\"\"\n"
        "    mut p = fresh().pair(xs)\n"
        "    p.v.append(9)\n"
        "    return len(xs)\n";
    write_file(UTIL, "\"\"\"U.\"\"\"\n"
                     "struct Pair:\n    \"\"\"d\"\"\"\n    v: List[int]\n\n"
                     "struct Box:\n    \"\"\"d\"\"\"\n    n: int\n\n"
                     "    def pair(self, v: List[int]) -> Pair:\n"
                     "        \"\"\"d\"\"\"\n        return Pair(v)\n\n"
                     "task fresh() -> Box:\n    \"\"\"d\"\"\"\n"
                     "    return Box(1)\n");
    char src[1024];
    char msg[VELO_LANG_EVAL_ERROR_MAX];
    snprintf(src, sizeof src,
             "\"\"\"App.\"\"\"\nfrom velo_ldr_util import fresh\n%s"
             "task main() -> int:\n    \"\"\"d\"\"\"\n    return t([1])\n",
             body);
    write_file(MAIN, src);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_merged_frozen(msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "immutable parameter 'xs'"), msg);

    snprintf(src, sizeof src,
             "\"\"\"A.\"\"\"\nfrom velo_ldr_util import fresh\n%s", body);
    write_file(A, src);
    write_file(MAIN, "\"\"\"App.\"\"\"\nfrom velo_ldr_a import t\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return t([1])\n");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          check_merged_frozen(msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, "immutable parameter 'xs'"), msg);
}

/* gitea #1385: a str read of an immutable parameter, handed to a `mut self`
 * builder whose result holds it, never freezes that result: a str holds no
 * object a share can reach. One verdict (accepted, and it runs) for the
 * bodies in a module two modules import, whether or not the main module
 * imports html itself, and for the same bodies in the main module. */
static const char k_html_bodies[] =
    "struct S:\n    \"\"\"d\"\"\"\n    name: str\n    n: int\n\n"
    "task cell(s: str) -> html.Element:\n    \"\"\"d\"\"\"\n"
    "    return html.td().text(s)\n\n"
    "task rows(xs: List[S], p: S) -> html.Element:\n    \"\"\"d\"\"\"\n"
    "    mut body = html.tbody()\n"
    "    for x in xs:\n"
    "        mut tr = html.tr()\n"
    "        tr.add(html.td().text(x.name))\n"
    "        tr.add(html.text(x.name))\n"
    "        tr.add(html.td().text(p.name))\n"
    "        tr.add(cell(p.name))\n"
    "        mut code = html.code().text(p.name)\n"
    "        tr.add(code)\n"
    "        body.add(tr)\n"
    "    return body\n\n"
    "task count(xs: List[S]) -> int:\n    \"\"\"d\"\"\"\n"
    "    return len(html.render(rows(xs, S(\"bc\", 2))))\n";

static void
check_html_bodies_run(const char *main_src)
{
    write_file(MAIN, main_src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL));
    /* <tbody><tr><td>a</td>a<td>bc</td><td>bc</td><code>bc</code></tr>
     * </tbody> */
    TEST_ASSERT_EQUAL_INT64(72, v.as.i);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

void
test_frozen_str_argument_verdict_is_one_in_every_module(void)
{
    char src[2048];
    snprintf(src, sizeof src, "\"\"\"B.\"\"\"\nimport html\n\n%s",
             k_html_bodies);
    write_file(B, src);
    write_file(A, "\"\"\"A.\"\"\"\nfrom velo_ldr_b import S, count\n\n"
                  "task via_a() -> int:\n    \"\"\"d\"\"\"\n"
                  "    return count([S(\"a\", 1)])\n");
    static const char *const imports[] = {"", "import html\n"};
    for (size_t i = 0; i < 2; i++) {
        snprintf(src, sizeof src,
                 "\"\"\"App.\"\"\"\n%sfrom velo_ldr_a import via_a\n"
                 "from velo_ldr_b import S, count\n\n"
                 "task main() -> int:\n    \"\"\"d\"\"\"\n"
                 "    return via_a() + count([S(\"a\", 1)]) - via_a()\n",
                 imports[i]);
        check_html_bodies_run(src);
    }
    snprintf(src, sizeof src,
             "\"\"\"App.\"\"\"\nimport html\n\n%s\n"
             "task main() -> int:\n    \"\"\"d\"\"\"\n"
             "    return count([S(\"a\", 1)])\n",
             k_html_bodies);
    check_html_bodies_run(src);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_import_scope_is_type_complete);
    RUN_TEST(test_import_scope_hides_every_shape);
    RUN_TEST(test_import_scope_hides_unimported_names);
    RUN_TEST(test_import_scope_keeps_intra_module_calls);
    RUN_TEST(test_star_import_sees_everything);
    RUN_TEST(test_import_is_not_transitive);
    RUN_TEST(test_import_scope_allows_module_internal_generic);
    RUN_TEST(test_const_is_importable);
    RUN_TEST(test_unimported_const_is_not_in_scope);
    RUN_TEST(test_unimported_stdlib_name_is_not_in_scope);
    RUN_TEST(test_stdlib_math_declares_no_builtin_name);
    RUN_TEST(test_unimported_module_task_does_not_shadow_a_builtin_in_the_vm);
    RUN_TEST(test_stdlib_module_resolves_without_a_file);
    RUN_TEST(test_stdlib_missing_imported_name);
    RUN_TEST(test_stdlib_task_inherits_its_module_provenance);
    RUN_TEST(test_local_file_does_not_shadow_a_stdlib_module);
    RUN_TEST(test_load_error_names_the_file_once);
    RUN_TEST(test_load_errors_name_the_right_file);
    RUN_TEST(test_duplicate_name_in_one_module_names_the_redeclaration);
    RUN_TEST(test_load_merge_and_run);
    RUN_TEST(test_load_diagnostic_names_the_imported_file);
    RUN_TEST(test_load_declaration_diagnostic_names_the_imported_file);
    RUN_TEST(test_unread_spawn_handle_names_the_imported_file);
    RUN_TEST(test_load_refine_of_is_per_module);
    RUN_TEST(test_load_invariant_ctor_is_per_module);
    RUN_TEST(test_load_invariant_name_collides_only_in_its_module);
    RUN_TEST(test_load_invariant_conversion_is_dotted);
    RUN_TEST(test_load_private_refine_of_is_refused);
    RUN_TEST(test_load_derived_enum_name_is_per_module);
    RUN_TEST(test_deprecated_module_warns_at_import);
    RUN_TEST(test_actions_fire_once_per_file);
    RUN_TEST(test_action_error_in_imported_module);
    RUN_TEST(test_deprecated_module_marks_its_tasks);
    RUN_TEST(test_imported_struct_method_provenance);
    RUN_TEST(test_imported_enum_method_provenance);
    RUN_TEST(test_transitive_import_warning_names_its_own_file);
    RUN_TEST(test_abi_in_imported_module_is_refused);
    RUN_TEST(test_bad_attribute_in_imported_module);
    RUN_TEST(test_compile_assert_in_imported_module);
    RUN_TEST(test_star_import_runs);
    RUN_TEST(test_imported_module_main_stays_callable);
    RUN_TEST(test_cycle_import_entry_main_refused);
    RUN_TEST(test_dotted_generator_value_refused);
    RUN_TEST(test_genexp_module_consumer_refused);
    RUN_TEST(test_prelude_comp_over_generator_refused);
    RUN_TEST(test_missing_imported_name);
    RUN_TEST(test_missing_module_file);
    RUN_TEST(test_import_cycle_terminates);
    RUN_TEST(test_self_import_terminates);
    RUN_TEST(test_cycle_back_into_main);
    RUN_TEST(test_imported_main_without_local_main_is_not_runnable);
    RUN_TEST(test_imported_module_main_is_a_callable_task);
    RUN_TEST(test_empty_module_import);
    RUN_TEST(test_empty_module_named_import_fails);
    RUN_TEST(test_dotted_import_resolves);
    RUN_TEST(test_dotted_import_alias_resolves);
    RUN_TEST(test_dotted_import_alias_clashes_with_declaration);
    RUN_TEST(test_dotted_import_duplicate_alias_is_rejected);
    RUN_TEST(test_dotted_import_is_not_flat_visible);
    RUN_TEST(test_dotted_import_clashes_with_a_declaration);
    RUN_TEST(test_from_import_alias_resolves);
    RUN_TEST(test_from_import_alias_hides_real_name);
    RUN_TEST(test_import_scope_index_agrees_with_the_scan);
    RUN_TEST(test_from_import_alias_coexists_with_local);
    RUN_TEST(test_from_import_alias_clashes_with_local);
    RUN_TEST(test_from_import_duplicate_alias_rejected);
    RUN_TEST(test_from_import_alias_clashes_with_qualifier);
    RUN_TEST(test_from_import_alias_sum_variant_rejected);
    RUN_TEST(test_struct_pattern_same_named_local_struct_at_imported_sum);
    RUN_TEST(test_same_named_local_struct_assigned_to_imported_sum_rejected);
    RUN_TEST(test_fail_same_named_local_error_into_imported_set_rejected_vm);
    RUN_TEST(
        test_fail_same_named_local_error_into_imported_set_rejected_native);
    RUN_TEST(test_propagate_same_named_local_error_into_imported_set_rejected);
    RUN_TEST(test_dotted_import_struct_and_enum);
    RUN_TEST(test_generic_method_dotted_alias);
    RUN_TEST(test_generic_method_from_alias);
    RUN_TEST(test_generic_method_two_arg_cross_module);
    RUN_TEST(test_typeof_cross_module_roundtrips);
    RUN_TEST(test_reserved_builtin_name_rejected);
    RUN_TEST(test_private_own_module_runs);
    RUN_TEST(test_private_flat_import_rejected);
    RUN_TEST(test_private_alias_import_rejected);
    RUN_TEST(test_private_dotted_access_rejected);
    RUN_TEST(test_private_wildcard_skips);
    RUN_TEST(test_dotted_import_protocol);
    RUN_TEST(test_imported_const_shadows_builtin_call);
    RUN_TEST(test_const_and_task_of_one_name_in_two_modules);
    RUN_TEST(test_const_against_imported_task_or_struct_refused);
    RUN_TEST(test_dotted_import_sum);
    RUN_TEST(test_recording_check_leaves_no_stale_stamps_for_the_vm);
    RUN_TEST(test_dotted_import_sum_pattern);
    RUN_TEST(test_dotted_import_function_value_runs);
    RUN_TEST(test_dotted_import_unknown_member);
    RUN_TEST(test_parse_error_in_imported_module_names_the_file);
    RUN_TEST(test_unimported_helper_name_is_mine_to_declare);
    RUN_TEST(test_declared_and_imported_name_collides);
    RUN_TEST(test_star_import_collides_and_says_how_to_fix);
    RUN_TEST(test_same_name_imported_from_two_modules);
    RUN_TEST(test_same_name_in_two_modules_importing_one_is_fine);
    RUN_TEST(test_two_modules_same_generic_task_instantiation_is_distinct);
    RUN_TEST(test_cross_module_same_named_error_structs_stay_distinct);
    RUN_TEST(test_imported_error_union_variants_ignore_local_shadows);
    RUN_TEST(test_dotted_const_generic_instantiation_is_refused);
    RUN_TEST(test_frozen_borrow_summary_of_an_imported_method);
    RUN_TEST(test_frozen_str_argument_verdict_is_one_in_every_module);
    return UNITY_END();
}
