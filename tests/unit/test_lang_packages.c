/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_packages.c
 * @brief Unit tests for packages (gitea #1430, docs/packages-design.md): a
 * directory is a package, `import vpk.mod` binds the whole path.
 *
 * Writes a package directory `vpk/` (modules `vpk/a.velo`, `vpk/b.velo`,
 * `vpk/sub/c.velo`) under the test working directory, the search root of an
 * entry written beside it. Pins resolution (absolute, under the entry's
 * directory; the stdlib first), the two load errors (a module beside a
 * package of its name, `import <package>`), the `from <package> import
 * <module>` rewrite, the qualifier fold, the head-segment name rules, and a
 * local hiding a package head.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#endif

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"
#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h" /* velo_lang_stdlib_source */
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */
#include "velo/session.h"   /* velo_session_getcwd */

#include "unity.h"

#define MAIN "velo_pkg_main.velo"
#define PKG "vpk"
#define SUB "vpk/sub"
#define MOD_A "vpk/a.velo"
#define MOD_B "vpk/b.velo"
#define MOD_C "vpk/sub/c.velo"
/* A module file named like the package: refused beside it. */
#define TWIN "vpk.velo"
/* A user package named like a standard module. */
#define MATH_PKG "math"
#define MATH_MOD "math/x.velo"
/* A user package named like the standard PACKAGE `gpu`. */
#define GPU_PKG "gpu"
#define GPU_MOD "gpu/mine.velo"
/* Package-internal modules (gitea #1977): `vpk._in`, and a top-level `_top`. */
#define MOD_IN "vpk/_in.velo"
#define MOD_TOP "_top.velo"
/* A file holding a standard module's own text (a user module whatever its
 * bytes). */
#define STD_TOML "toml.velo"
/* A sub-package module that imports `vpk._in` from inside its subtree. */
#define MOD_D "vpk/sub/d.velo"
/* A package-internal PACKAGE `vpk._impl`: its module `x`, and its own
 * internal module `_deep`, which `x` imports. */
#define IMPL "vpk/_impl"
#define MOD_IMPL_X "vpk/_impl/x.velo"
#define MOD_IMPL_DEEP "vpk/_impl/_deep.velo"

static void
make_dir(const char *path)
{
#if defined(_WIN32)
    (void)_mkdir(path);
#else
    (void)mkdir(path, 0700);
#endif
}

/* remove() deletes an empty directory on POSIX, not on Windows. */
static void
remove_dir(const char *path)
{
#if defined(_WIN32)
    (void)_rmdir(path);
#else
    (void)remove(path);
#endif
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(data), fwrite(data, 1, strlen(data), f));
    fclose(f);
}

void
setUp(void)
{
    velo_scheduler_reset_ids(); /* the loader spins an engine per file read */
    make_dir(PKG);
    make_dir(SUB);
    write_file(MOD_A, "\"\"\"Module vpk.a.\"\"\"\n"
                      "from vpk import b\n"
                      "struct P:\n    \"\"\"A point.\"\"\"\n    x: int\n"
                      "enum Color:\n    RED, GREEN\n"
                      "task twice(n: int) -> int:\n    \"\"\"Doubles.\"\"\"\n"
                      "    return b.inc(n) * 2 - 2\n");
    write_file(MOD_B, "\"\"\"Module vpk.b.\"\"\"\n"
                      "task inc(n: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                      "    return n + 1\n");
    write_file(MOD_C, "\"\"\"Module vpk.sub.c.\"\"\"\n"
                      "task three() -> int:\n    \"\"\"Three.\"\"\"\n"
                      "    return 3\n"
                      "task who() -> str:\n    \"\"\"Its name.\"\"\"\n"
                      "    return __name__\n");
}

void
tearDown(void)
{
    remove(MAIN);
    remove(TWIN);
    remove(MOD_A);
    remove(MOD_B);
    remove(MOD_C);
    remove(MOD_D);
    remove(MOD_IN);
    remove(MOD_TOP);
    remove(STD_TOML);
    remove(MOD_IMPL_X);
    remove(MOD_IMPL_DEEP);
    remove_dir(IMPL);
    remove("vpkx/e.velo");
    remove_dir("vpkx");
    remove(MATH_MOD);
    remove_dir(MATH_PKG);
    remove(GPU_MOD);
    remove_dir(GPU_PKG);
    remove_dir(SUB);
    remove_dir(PKG);
}

/* Load MAIN holding @p src and run its main on the VM: its int result, or
 * fail the test. */
static int64_t
run_main(const char *src)
{
    write_file(MAIN, src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_load_file(MAIN, &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    rc = velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_loaded_free(&loaded);
    return v.as.i;
}

/* Load (and, when it loads, type-check) MAIN holding @p src: it must fail,
 * with @p want in the message. */
static void
expect_refused(const char *src, const char *want)
{
    write_file(MAIN, src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_load_file(MAIN, &loaded, &diag);
    if (rc == VELO_SUCCESS) {
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
    }
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
}

#define ENTRY(imports, body)                                                   \
    "\"\"\"App.\"\"\"\n" imports "task main() -> int:\n"                       \
    "    \"\"\"Entry.\"\"\"\n" body

/* `import vpk.a` binds the whole path: its task, its struct's constructor,
 * an enum member through the double dot, and a dotted type annotation. The
 * module's own `from vpk import b` resolves absolutely, beside it. */
void
test_dotted_import_binds_the_whole_path(void)
{
    TEST_ASSERT_EQUAL_INT64(
        25, run_main(ENTRY("import vpk.a\n",
                           "    p: vpk.a.P = vpk.a.P(10)\n"
                           "    c: vpk.a.Color = vpk.a.Color.GREEN\n"
                           "    return vpk.a.twice(p.x) + int(c) + 4\n")));
}

/* `import vpk.a as m` binds `m`; `from vpk.a import twice` binds the name;
 * `from vpk import b` and `from vpk import b as q` bind a module. */
void
test_alias_and_from_forms(void)
{
    TEST_ASSERT_EQUAL_INT64(
        31, run_main(ENTRY("import vpk.a as m\nfrom vpk.a import twice\n"
                           "from vpk import b\nfrom vpk import b as q\n",
                           "    return m.twice(3) + twice(4) + b.inc(5) + "
                           "q.inc(10)\n")));
}

/* Three segments, and whitespace around the dots (canonicalized away). */
void
test_three_segments_and_spaced_dots(void)
{
    TEST_ASSERT_EQUAL_INT64(
        6, run_main(ENTRY("import vpk . sub . c\nimport vpk.sub.c as c2\n",
                          "    return vpk.sub.c.three() + c2.three()\n")));
}

/* A package declares nothing: `import vpk` names the package's modules. */
void
test_import_of_a_package_lists_its_modules(void)
{
    expect_refused(ENTRY("import vpk\n", "    return 0\n"),
                   "'vpk' is a package, not a module; import one of its "
                   "modules (import vpk.<module>): vpk.a, vpk.b");
}

/* `from vpk import <x>` names a MODULE of the package, never a declaration;
 * `from vpk import *` has nothing to bring. */
void
test_from_package_names_only_modules(void)
{
    expect_refused(ENTRY("from vpk import twice\n", "    return 0\n"),
                   "package 'vpk' has no module 'twice'");
    expect_refused(ENTRY("from vpk import *\n", "    return 0\n"),
                   "'vpk' is a package: import its modules by name");
}

/* `vpk.velo` beside `vpk/` is a load error, whichever is imported. */
void
test_module_beside_package_is_refused(void)
{
    write_file(TWIN, "\"\"\"Twin.\"\"\"\n");
    expect_refused(ENTRY("import vpk.b\n", "    return 0\n"),
                   "'vpk' is both a module (vpk.velo) and a package "
                   "directory (vpk/)");
    expect_refused(ENTRY("import vpk\n", "    return 0\n"),
                   "'vpk' is both a module");
}

/* The head `vpk` is the local name `import vpk.a` binds: two package
 * imports sharing it are fine, a declaration or a one-word qualifier named
 * like it is not. */
void
test_head_segment_name_rules(void)
{
    TEST_ASSERT_EQUAL_INT64(
        7, run_main(ENTRY("import vpk.a\nimport vpk.b\n",
                          "    return vpk.a.twice(1) + vpk.b.inc(4)\n")));
    expect_refused(ENTRY("import vpk.a\n"
                         "task vpk() -> int:\n    \"\"\"Clash.\"\"\"\n"
                         "    return 1\n",
                         "    return 0\n"),
                   "'vpk' names an imported module here");
    expect_refused(
        ENTRY("import vpk.a as vpk\nimport vpk.b\n", "    return 0\n"),
        "the module qualifier 'vpk' is bound to two different "
        "modules");
}

/* A local named like a package head would be read as the qualifier (the
 * fold runs before scopes exist), so it is an error, never a silent pick. */
void
test_local_hiding_a_package_head_is_refused(void)
{
    expect_refused(
        ENTRY("import vpk.b\n", "    vpk = 3\n    return vpk.b.inc(vpk)\n"),
        "the local 'vpk' hides the package qualifier 'vpk.b'");
    /* A local of that name that never meets the qualifier is fine. */
    TEST_ASSERT_EQUAL_INT64(
        3, run_main(ENTRY("import vpk.b\n", "    vpk = 3\n    return vpk\n")));
}

/* A procedural macro that BUILDS `vpk.b.inc(e)` as nested Attr values names
 * the package module the way parsed source does: its reified tree folds. */
void
test_macro_built_package_path_folds(void)
{
    TEST_ASSERT_EQUAL_INT64(
        42, run_main("\"\"\"App.\"\"\"\nimport vpk.b\nfrom ast import *\n"
                     "@macro\ntask bump(e: Expr) -> Expr:\n"
                     "    \"\"\"Builds vpk.b.inc(e).\"\"\"\n"
                     "    return Call(Attr(Attr(Ident(\"vpk\"), \"b\"), "
                     "\"inc\"), [e])\n"
                     "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
                     "    return @bump(41)\n"));
}

/* ...and so does an ITEM macro's method body. */
void
test_item_macro_built_package_path_folds(void)
{
    TEST_ASSERT_EQUAL_INT64(
        10,
        run_main(
            "\"\"\"App.\"\"\"\nimport vpk.b\nfrom ast import *\n"
            "@macro\ntask add_next(sd: StructDecl) -> List[TaskDecl]:\n"
            "    \"\"\"Adds next(self), vpk.b.inc of the first field.\"\"\"\n"
            "    ps: List[Param] = [Param(\"self\", Type(sd.name, []))]\n"
            "    v: Expr = Attr(Ident(\"self\"), sd.fields[0].name)\n"
            "    c: Expr = Call(Attr(Attr(Ident(\"vpk\"), \"b\"), \"inc\"), "
            "[v])\n"
            "    body: List[Stmt] = [Return(True, c)]\n"
            "    return [TaskDecl(\"next\", ps, True, Type(\"int\", []), "
            "body)]\n"
            "@add_next\nstruct Counter:\n    \"\"\"A counter.\"\"\"\n"
            "    n: int\n"
            "task main() -> int:\n    \"\"\"Entry.\"\"\"\n"
            "    c: Counter = Counter(9)\n    return c.next()\n"));
}

/* The stdlib is searched first: `math` stays the standard module even with
 * a user package directory `math/` holding modules. */
void
test_stdlib_is_searched_first(void)
{
    make_dir(MATH_PKG);
    write_file(MATH_MOD, "\"\"\"A user module math.x.\"\"\"\n");
    TEST_ASSERT_EQUAL_INT64(
        4,
        run_main(ENTRY("import math\n", "    return int(math.sqrt(16.0))\n")));
}

/* Whether a load of @p src (written to MAIN) imports module @p name
 * anywhere: every module's imports ride in the merged program's items. */
static bool
load_imports(const char *src, const char *name)
{
    write_file(MAIN, src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    bool found = false;
    const velo_ast_node_t *prog = loaded.merged;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        found = found ||
                (d->kind == VELO_AST_IMPORT && d->text_len == strlen(name) &&
                 strncmp(d->text, name, d->text_len) == 0);
    }
    velo_lang_loaded_free(&loaded);
    return found;
}

/* `html` stays lean: `import html` never loads xml (the user's ruling on
 * gitea #1925: the xml -> html bridge is svg's `to_html`), while `import
 * svg` does. */
void
test_stdlib_html_loads_no_xml(void)
{
    TEST_ASSERT_FALSE(
        load_imports(ENTRY("import html\n", "    return 0\n"), "xml"));
    TEST_ASSERT_TRUE(
        load_imports(ENTRY("import html\n", "    return 0\n"), "html"));
    TEST_ASSERT_TRUE(
        load_imports(ENTRY("import svg\n", "    return 0\n"), "xml"));
}

/* The standard package `gpu` resolves like a user one: `import gpu.cuda`,
 * `from gpu import cuda`, and `import gpu` lists its modules. */
void
test_stdlib_package_resolves(void)
{
    TEST_ASSERT_EQUAL_INT64(
        16,
        run_main(ENTRY(
            "import gpu.cuda\nfrom gpu import cuda as c\n",
            "    a = gpu.cuda.CudaError(7, gpu.cuda.CudaSource.DRIVER, \"a\")\n"
            "    b = c.CudaError(9, c.CudaSource.NVRTC, \"b\")\n"
            "    return a.code + b.code\n")));
    expect_refused(ENTRY("import gpu\n", "    return 0\n"),
                   "'gpu' is a package, not a module; import one of its "
                   "modules (import gpu.<module>): gpu.cuda");
}

/* A standard package reserves its first segment: a user `gpu/mine.velo`
 * is never looked at (DEC-PKG-4), in either import form. */
void
test_stdlib_package_reserves_its_name(void)
{
    make_dir(GPU_PKG);
    write_file(GPU_MOD, "\"\"\"A user module gpu.mine.\"\"\"\n");
    expect_refused(ENTRY("import gpu.mine\n", "    return 0\n"),
                   "standard package 'gpu' has no module 'mine' (a standard "
                   "package's name is reserved");
    expect_refused(ENTRY("from gpu import mine\n", "    return 0\n"),
                   "standard package 'gpu' has no module 'mine'");
}

/* `cuda` moved to `gpu.cuda`: the old name still binds `cuda` (a rename
 * row; it warns, which a load without a diagnostic list does not show). */
void
test_renamed_module_keeps_its_old_name(void)
{
    TEST_ASSERT_EQUAL_INT64(
        3, run_main(ENTRY(
               "import cuda\n",
               "    e = cuda.CudaError(3, cuda.CudaSource.DRIVER, \"x\")\n"
               "    return e.code\n")));
}

/* A module's `__name__` is its whole dotted path, however the importer
 * spells or aliases it; the entry module's is "__main__". */
void
test_module_name_is_the_dotted_path(void)
{
    TEST_ASSERT_EQUAL_INT64(
        7, run_main(ENTRY("import vpk.sub.c\nimport vpk.sub.c as k\n",
                          "    mut n = 0\n"
                          "    if vpk.sub.c.who() == \"vpk.sub.c\":\n"
                          "        n += 1\n"
                          "    if k.who() == \"vpk.sub.c\":\n"
                          "        n += 2\n"
                          "    if __name__ == \"__main__\":\n"
                          "        n += 4\n"
                          "    return n\n")));
}

/* Write the package-internal module `vpk._in` and `vpk.sub.d`, which imports
 * it from inside the package's subtree. */
static void
write_internal_modules(void)
{
    write_file(MOD_IN, "\"\"\"Module vpk._in.\"\"\"\n"
                       "task seven() -> int:\n    \"\"\"Seven.\"\"\"\n"
                       "    return 7\n");
    write_file(MOD_D, "\"\"\"Module vpk.sub.d.\"\"\"\n"
                      "import vpk._in\n"
                      "task eight() -> int:\n    \"\"\"Eight.\"\"\"\n"
                      "    return vpk._in.seven() + 1\n");
}

/* A `_`-led module is package-internal (gitea #1977): a module of its
 * package's subtree imports it, a sibling (`from vpk import _in`) and a
 * sub-package's module (`import vpk._in`) alike, and its non-`_` names are
 * plain names to them. */
void
test_internal_module_imports_from_its_package(void)
{
    write_internal_modules();
    write_file(MOD_A, "\"\"\"Module vpk.a.\"\"\"\n"
                      "from vpk import _in\n"
                      "import vpk.sub.d\n"
                      "task both() -> int:\n    \"\"\"Fifteen.\"\"\"\n"
                      "    return _in.seven() + vpk.sub.d.eight()\n");
    TEST_ASSERT_EQUAL_INT64(
        15, run_main(ENTRY("import vpk.a\n", "    return vpk.a.both()\n")));
}

/* Outside its package every import form of `vpk._in` is refused, at the
 * import, naming the package and the rule; a module importing one that
 * imports it inside the package is fine (that is the point). */
void
test_internal_module_refused_outside_its_package(void)
{
    write_internal_modules();
    const char *want = "module 'vpk._in' is internal to package 'vpk' (a "
                       "leading '_' on a module or package: only modules "
                       "under 'vpk' import it)";
    expect_refused(ENTRY("import vpk._in\n", "    return 0\n"), want);
    expect_refused(ENTRY("from vpk import _in\n", "    return 0\n"), want);
    expect_refused(ENTRY("import vpk._in as x\n", "    return 0\n"), want);
    expect_refused(ENTRY("from vpk._in import seven\n", "    return 0\n"),
                   want);
    expect_refused(ENTRY("from vpk import b, _in\n", "    return 0\n"), want);
    TEST_ASSERT_EQUAL_INT64(8,
                            run_main(ENTRY("import vpk.sub.d\n",
                                           "    return vpk.sub.d.eight()\n")));
}

/* A package named like the internal one's package is not its subtree: `vpkx`
 * is no module under `vpk`. */
void
test_internal_module_package_prefix_is_whole_segments(void)
{
    write_internal_modules();
    make_dir("vpkx");
    write_file("vpkx/e.velo", "\"\"\"Module vpkx.e.\"\"\"\n"
                              "import vpk._in\n"
                              "task f() -> int:\n    \"\"\"Seven.\"\"\"\n"
                              "    return vpk._in.seven()\n");
    expect_refused(ENTRY("import vpkx.e\n", "    return 0\n"),
                   "module 'vpk._in' is internal to package 'vpk'");
}

/* A package whose name starts with `_` is internal like a module: `vpk._impl.x`
 * is imported under `vpk` only. Of several `_` segments the last decides, so
 * `vpk._impl._deep` is internal to `vpk._impl`: `vpk._impl.x` imports it,
 * `vpk.a` does not. */
void
test_internal_package_directory(void)
{
    make_dir(IMPL);
    write_file(MOD_IMPL_DEEP, "\"\"\"Module vpk._impl._deep.\"\"\"\n"
                              "task two() -> int:\n    \"\"\"Two.\"\"\"\n"
                              "    return 2\n");
    write_file(MOD_IMPL_X, "\"\"\"Module vpk._impl.x.\"\"\"\n"
                           "from vpk._impl import _deep\n"
                           "task four() -> int:\n    \"\"\"Four.\"\"\"\n"
                           "    return _deep.two() * 2\n");
    write_file(MOD_A, "\"\"\"Module vpk.a.\"\"\"\n"
                      "from vpk._impl import x\n"
                      "task five() -> int:\n    \"\"\"Five.\"\"\"\n"
                      "    return x.four() + 1\n");
    TEST_ASSERT_EQUAL_INT64(
        5, run_main(ENTRY("import vpk.a\n", "    return vpk.a.five()\n")));

    const char *want = "module 'vpk._impl.x' is internal to package 'vpk' (a "
                       "leading '_' on a module or package: only modules "
                       "under 'vpk' import it)";
    expect_refused(ENTRY("import vpk._impl.x\n", "    return 0\n"), want);
    expect_refused(ENTRY("from vpk._impl import x\n", "    return 0\n"), want);
    expect_refused(ENTRY("from vpk._impl.x import four\n", "    return 0\n"),
                   want);

    write_file(MOD_A, "\"\"\"Module vpk.a.\"\"\"\n"
                      "from vpk._impl import _deep\n"
                      "task five() -> int:\n    \"\"\"Five.\"\"\"\n"
                      "    return _deep.two() + 3\n");
    expect_refused(ENTRY("import vpk.a\n", "    return 0\n"),
                   "module 'vpk._impl._deep' is internal to package "
                   "'vpk._impl'");
}

/* A top-level `_top` belongs to the top level of its root: every module of
 * the program imports it, the entry included. */
void
test_top_level_internal_module_is_the_roots(void)
{
    write_file(MOD_TOP, "\"\"\"Module _top.\"\"\"\n"
                        "task nine() -> int:\n    \"\"\"Nine.\"\"\"\n"
                        "    return 9\n");
    write_file(MOD_B, "\"\"\"Module vpk.b.\"\"\"\n"
                      "import _top\n"
                      "task inc(n: int) -> int:\n    \"\"\"Adds nine.\"\"\"\n"
                      "    return n + _top.nine()\n");
    TEST_ASSERT_EQUAL_INT64(
        19, run_main(ENTRY("import _top\nimport vpk.b\n",
                           "    return vpk.b.inc(_top.nine()) + 1\n")));
}

/* The `velo --test` runner reaches a package's internal module, as it
 * reaches a `_name`; a query rooted above the package reads a module of it
 * as its entry, whose dotted name is then its path under that root. */
void
test_internal_module_test_runner_and_query(void)
{
    write_internal_modules();
    const char *src = ENTRY("import vpk._in\n", "    return vpk._in.seven()\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_error_code_t rc =
        velo_lang_load_tests(MAIN, src, strlen(src), &loaded, &diags, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_loaded_free(&loaded);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_diag_list_init(&diags);
    rc = velo_lang_load_rooted(MOD_D, "", NULL, 0, &loaded, &diags, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_loaded_free(&loaded);
    velo_lang_diag_list_destroy(&diags);

    /* The same entry spelled absolutely (`--in $PWD/vpk/sub/d.velo`): the
     * working-directory root names it by its path under the cwd. */
    char *cwd = velo_session_getcwd(NULL);
    TEST_ASSERT_NOT_NULL(cwd);
    char abs_d[1024];
    snprintf(abs_d, sizeof(abs_d), "%s/%s", cwd, MOD_D);
    free(cwd);
    velo_lang_diag_list_init(&diags);
    rc = velo_lang_load_rooted(abs_d, "", NULL, 0, &loaded, &diags, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_loaded_free(&loaded);
    velo_lang_diag_list_destroy(&diags);

    /* Under that query, `q.x` resolves in the entry's directory, so its
     * importer name is `q.x` (what it was imported as), not its path under
     * the query's root: its `import q._z` is inside `q`. */
    make_dir(SUB "/q");
    write_file(SUB "/q/_z.velo", "\"\"\"Module q._z.\"\"\"\n"
                                 "task z() -> int:\n    \"\"\"Z.\"\"\"\n"
                                 "    return 1\n");
    write_file(SUB "/q/x.velo", "\"\"\"Module q.x.\"\"\"\n"
                                "import q._z\n"
                                "task x() -> int:\n    \"\"\"X.\"\"\"\n"
                                "    return q._z.z()\n");
    write_file(MOD_D, "\"\"\"Module vpk.sub.d.\"\"\"\n"
                      "import q.x\n"
                      "task eight() -> int:\n    \"\"\"Eight.\"\"\"\n"
                      "    return q.x.x() + 7\n");
    velo_lang_diag_list_init(&diags);
    rc = velo_lang_load_rooted(MOD_D, "", NULL, 0, &loaded, &diags, &diag);
    remove(SUB "/q/_z.velo");
    remove(SUB "/q/x.velo");
    remove_dir(SUB "/q");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_loaded_free(&loaded);
    velo_lang_diag_list_destroy(&diags);
}

/* An entry `stdlib:<module>.velo` loads AS that standard module (a census
 * sweeps src/velo/lang/stdlib/ by name), so toml's import of the internal
 * `_tomlparse` holds and its import of toml back is the same module; a file
 * holding the module's text is a user module whatever its bytes, and its
 * import of the internal one is refused. */
void
test_stdlib_entry_by_name_is_that_module(void)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_lang_load_file("stdlib:toml.velo", &loaded, &diag);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);

    diag = (velo_lang_eval_diag_t){0};
    rc = velo_lang_load_file("stdlib:nosuchmodule.velo", &loaded, &diag);
    if (rc == VELO_SUCCESS) {
        velo_lang_loaded_free(&loaded);
    }
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);

    const char *text = velo_lang_stdlib_source("toml", 4);
    TEST_ASSERT_NOT_NULL(text);
    write_file(STD_TOML, text);
    diag = (velo_lang_eval_diag_t){0};
    rc = velo_lang_load_file(STD_TOML, &loaded, &diag);
    if (rc == VELO_SUCCESS) {
        velo_lang_loaded_free(&loaded);
    }
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "is internal to the standard library"), diag.msg);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_dotted_import_binds_the_whole_path);
    RUN_TEST(test_alias_and_from_forms);
    RUN_TEST(test_three_segments_and_spaced_dots);
    RUN_TEST(test_import_of_a_package_lists_its_modules);
    RUN_TEST(test_from_package_names_only_modules);
    RUN_TEST(test_module_beside_package_is_refused);
    RUN_TEST(test_head_segment_name_rules);
    RUN_TEST(test_local_hiding_a_package_head_is_refused);
    RUN_TEST(test_macro_built_package_path_folds);
    RUN_TEST(test_item_macro_built_package_path_folds);
    RUN_TEST(test_stdlib_is_searched_first);
    RUN_TEST(test_stdlib_html_loads_no_xml);
    RUN_TEST(test_stdlib_package_resolves);
    RUN_TEST(test_stdlib_package_reserves_its_name);
    RUN_TEST(test_renamed_module_keeps_its_old_name);
    RUN_TEST(test_module_name_is_the_dotted_path);
    RUN_TEST(test_internal_module_imports_from_its_package);
    RUN_TEST(test_internal_module_refused_outside_its_package);
    RUN_TEST(test_internal_module_package_prefix_is_whole_segments);
    RUN_TEST(test_internal_package_directory);
    RUN_TEST(test_top_level_internal_module_is_the_roots);
    RUN_TEST(test_internal_module_test_runner_and_query);
    RUN_TEST(test_stdlib_entry_by_name_is_that_module);
    return UNITY_END();
}
