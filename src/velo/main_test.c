/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file main_test.c
 * @brief Executable: `velo --test [path...]`, the test runner
 * (docs/testing-dream.md, slice S1).
 *
 * The runner is a velo program this file writes: it imports the modules under
 * test, spawns each `@test` task as the child of its own isolating `Domain`,
 * reads the outcome as a value (`await h ! TaskFault`), and writes one record
 * per test to the stdout it started with, while each test's own stdout goes
 * to stderr. Being an ordinary program, it runs on either backend. This file
 * picks the modules, finds their tests, writes the runner, runs it, and
 * renders the records as the report: human lines, or `--json` objects.
 */

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
#include <io.h>
#include <process.h>
#elif !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "velo/cli.h"
#include "velo/file.h"
#include "velo/hashkey.h" /* velo_hash_state: the runner's level */
#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h"
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/facts.h"
#include "velo/lang/faultmsg.h" /* the budget fault's text */
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/meta.h"
#include "velo/lang/print_stream.h"
#include "velo/lang/scratch_file.h"
#include "velo/lang/string.h" /* velo_lang_parse_int_literal */
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h"
#include "velo/profile.h" /* the runner's profile */
#include "velo/stop_signal.h"
#include "velo/text_out.h"
#include "velo/timer.h" /* virtual time for the tests */
#include "velo/types.h" /* VELO_ERROR_DEADLINE, VELO_ERROR_MEMORY_BUDGET */
#include "velo/utils/log.h"

#include "main_internal.h"

/* The name the runner's file has: in the modules' directory, so its imports
 * resolve as theirs do. It is never written to disk. */
#define RUNNER_FILE "velo_test_runner.velo"

/* A growable string. `oom` is sticky: every append after a failure is a
 * no-op, and the caller checks it once. */
typedef struct {
    char *s;
    size_t n;
    size_t cap;
    bool oom;
} sbuf_t;

static void
sb_putn(sbuf_t *b, const char *s, size_t n)
{
    if (b->oom) {
        return;
    }
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap == 0 ? 256 : b->cap;
        while (cap < b->n + n + 1) {
            cap *= 2;
        }
        char *grown = realloc(b->s, cap);
        if (grown == NULL) {
            b->oom = true;
            return;
        }
        b->s = grown;
        b->cap = cap;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = '\0';
}

static void
sb_puts(sbuf_t *b, const char *s)
{
    sb_putn(b, s, strlen(s));
}

static void
sb_printf(sbuf_t *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        b->oom = true;
        return;
    }
    char *tmp = malloc((size_t)n + 1);
    if (tmp == NULL) {
        b->oom = true;
        return;
    }
    va_start(ap, fmt);
    (void)vsnprintf(tmp, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_putn(b, tmp, (size_t)n);
    free(tmp);
}

/* One error type a fallible test may return: how the runner spells it, and
 * its field count (a pattern names every field). */
typedef struct {
    char spell[96]; /* the runner's name for it */
    int arity;
    bool ambient; /* a builtin error: `Name(text, code)` */
} test_err_t;

#define TEST_ERRS_MAX 8

/* A test's deadline when its `@test` names none (docs/testing-dream.md 8.5):
 * virtual time, so it bounds only the time the test asks for. */
#define TEST_DEADLINE "10s"

/* The backends a test runs on: the index of its result. */
enum { BK_VM = 0, BK_NATIVE = 1, BK_N = 2 };

/* One test's outcome on one backend. */
typedef struct {
    bool ran;
    bool failed;
    bool declined; /* the C backend refused it: it did not run */
    long long ms;  /* virtual ms: past 2^31 on an LLP64 long */
    long line;
    char *text; /* the fault's text, the error's rendering, or the decline */
    bool is_error;
} test_result_t;

/* One test. */
typedef struct {
    char *module; /* the module's import name */
    char *task;
    char *path;         /* the module's file */
    char *deadline;     /* the `@test[deadline=]` spelling, or the default's */
    char *memory[BK_N]; /* each run's budget spelling, or NULL: unbounded */
    long line;          /* the test's declaration */
    test_err_t errs[TEST_ERRS_MAX];
    int nerrs;
    test_result_t res[BK_N]; /* filled by the runs */
} test_case_t;

typedef struct {
    test_case_t *v;
    size_t n;
    size_t cap;
} test_list_t;

/* The module files the run selects, by import name, in one directory. */
typedef struct {
    char *dir; /* with its separator, or "" */
    char **names;
    size_t n;
    size_t cap;
    /* A one-backend run: a budget fault may name its raw allocation line. Under
     * --both the two backends cross the budget on different statements, so the
     * line would make agreeing failures diverge. */
    bool one_backend;
} module_set_t;

static void
module_set_free(module_set_t *m)
{
    for (size_t i = 0; i < m->n; i++) {
        free(m->names[i]);
    }
    free((void *)m->names);
    free(m->dir);
}

static void
test_list_free(test_list_t *t)
{
    for (size_t i = 0; i < t->n; i++) {
        free(t->v[i].module);
        free(t->v[i].task);
        free(t->v[i].path);
        free(t->v[i].deadline);
        for (int b = 0; b < BK_N; b++) {
            free(t->v[i].memory[b]);
            free(t->v[i].res[b].text);
        }
    }
    free(t->v);
}

static char *
dup_n(const char *s, size_t n)
{
    char *d = malloc(n + 1);
    if (d != NULL) {
        memcpy(d, s, n);
        d[n] = '\0';
    }
    return d;
}

static bool
ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s);
    size_t k = strlen(suffix);
    return n >= k && strcmp(s + n - k, suffix) == 0;
}

/* Index of the last path separator in @p p, or -1. */
static long
last_sep(const char *p)
{
    long at = -1;
    for (long i = 0; p[i] != '\0'; i++) {
        if (p[i] == '/'
#ifdef _WIN32
            || p[i] == '\\'
#endif
        ) {
            at = i;
        }
    }
    return at;
}

/* Add module @p name (no extension) of directory @p dir to @p m: false on a
 * second directory (reported) or OOM. */
static bool
module_set_add(module_set_t *m, const char *dir, size_t dlen, const char *name,
               size_t nlen)
{
    if (m->dir == NULL) {
        m->dir = dup_n(dir, dlen);
        if (m->dir == NULL) {
            return false;
        }
    } else if (strlen(m->dir) != dlen || memcmp(m->dir, dir, dlen) != 0) {
        velo_text_printf(stderr,
                         "velo: --test: the modules must be in one "
                         "directory ('%s' and '%.*s')\n",
                         m->dir, (int)dlen, dir);
        return false;
    }
    for (size_t i = 0; i < m->n; i++) {
        if (strlen(m->names[i]) == nlen &&
            memcmp(m->names[i], name, nlen) == 0) {
            return true;
        }
    }
    if (m->n == m->cap) {
        size_t cap = m->cap == 0 ? 8 : m->cap * 2;
        char **grown = (char **)realloc((void *)m->names, cap * sizeof(char *));
        if (grown == NULL) {
            return false;
        }
        m->names = grown;
        m->cap = cap;
    }
    m->names[m->n] = dup_n(name, nlen);
    if (m->names[m->n] == NULL) {
        return false;
    }
    m->n++;
    return true;
}

/* Is @p name (@p len bytes) one identifier, the only thing an import can
 * name? A keyword is not: the lexer is asked, so the two cannot disagree. */
static bool
module_name_ok(const char *name, size_t len)
{
    if (len == 0 || !(isalpha((unsigned char)name[0]) || name[0] == '_')) {
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        if (!(isalnum((unsigned char)name[i]) || name[i] == '_')) {
            return false;
        }
    }
    velo_token_list_t toks = {0};
    bool ok = velo_lexer_run(name, len, &toks) == VELO_SUCCESS &&
              toks.count > 0 && toks.tokens[0].kind == VELO_TOK_IDENT &&
              toks.tokens[0].length == len;
    velo_token_list_destroy(&toks);
    return ok;
}

/* Does @p dir hold the file @p name + @p suffix? */
static bool
file_exists_in(const char *dir, const char *name, size_t nlen,
               const char *suffix)
{
    char p[VELO_FILE_PATH_MAX];
    int n = snprintf(p, sizeof p, "%s%.*s%s", dir, (int)nlen, name, suffix);
    velo_file_info_t info = {0};
    return n > 0 && (size_t)n < sizeof p &&
           velo_file_stat(p, &info) == VELO_SUCCESS && info.is_file;
}

/* A .velo file: its module, and for `x.velo` the `x_test.velo` beside it.
 * A file whose name is no module name is an error when named (@p listed
 * false), skipped with a note when a directory listing found it. */
static bool
select_file(module_set_t *m, const char *path, bool listed)
{
    long sep = last_sep(path);
    size_t dlen = (size_t)(sep + 1);
    const char *base = path + dlen;
    size_t blen = strlen(base) - strlen(".velo");
    if (!module_name_ok(base, blen)) {
        velo_text_printf(stderr,
                         "velo: --test: %s '%s': its name is no module name "
                         "(one identifier, not a keyword)\n",
                         listed ? "skipping" : "cannot test", path);
        return listed;
    }
    if (!module_set_add(m, path, dlen, base, blen)) {
        return false;
    }
    if (!velo_ast_path_is_test_module(base, blen) &&
        file_exists_in(m->dir, base, blen, "_test.velo")) {
        char tn[512];
        int n = snprintf(tn, sizeof tn, "%.*s_test", (int)blen, base);
        return n > 0 && (size_t)n < sizeof tn &&
               module_set_add(m, path, dlen, tn, (size_t)n);
    }
    return true;
}

static int
cmp_entry(const void *a, const void *b)
{
    const velo_dir_entry_t *x = a;
    const velo_dir_entry_t *y = b;
    return strcmp(x->name, y->name);
}

/* A directory: every .velo file directly in it (DEC-TEST-27 (a)). */
static bool
select_dir(module_set_t *m, const char *dir)
{
    velo_dir_listing_t ls = {0};
    if (velo_file_readdir_rooted(dir, &ls) != VELO_SUCCESS) {
        velo_text_printf(stderr, "velo: --test: cannot list '%s'\n", dir);
        return false;
    }
    if (ls.count > 1) {
        qsort(ls.entries, ls.count, sizeof ls.entries[0], cmp_entry);
    }
    size_t dl = strlen(dir);
    bool sep = dl > 0 && dir[dl - 1] != '/' && dir[dl - 1] != '\\';
    bool ok = true;
    for (size_t i = 0; ok && i < ls.count; i++) {
        const char *nm = ls.entries[i].name;
        if (ls.entries[i].is_dir || !ends_with(nm, ".velo") ||
            strcmp(nm, RUNNER_FILE) == 0) {
            continue;
        }
        char p[VELO_FILE_PATH_MAX];
        int n = snprintf(p, sizeof p, "%s%s%s", dir, sep ? "/" : "", nm);
        ok = n > 0 && (size_t)n < sizeof p && select_file(m, p, true);
    }
    velo_file_dir_listing_free(&ls);
    return ok;
}

/* The modules @p cli's paths select (none: the working directory). */
static bool
select_modules(const CliConfig *cli, module_set_t *m)
{
    int n = cli->script_path != NULL ? 1 + cli->prog_argc : 0;
    if (n == 0) {
        return select_dir(m, ".");
    }
    for (int i = 0; i < n; i++) {
        const char *p = i == 0 ? cli->script_path : cli->prog_argv[i - 1];
        velo_file_info_t info = {0};
        if (velo_file_stat(p, &info) != VELO_SUCCESS || !info.exists) {
            velo_text_printf(stderr, "velo: --test: no such path '%s'\n", p);
            return false;
        }
        if (info.is_dir) {
            if (!select_dir(m, p)) {
                return false;
            }
            continue;
        }
        if (strcmp(p + last_sep(p) + 1, RUNNER_FILE) == 0) {
            velo_text_printf(stderr,
                             "velo: --test: '%s' is the name the runner takes; "
                             "rename it\n",
                             p);
            return false;
        }
        if (!ends_with(p, ".velo")) {
            velo_text_printf(stderr, "velo: --test: '%s' is not a .velo file\n",
                             p);
            return false;
        }
        if (!select_file(m, p, false)) {
            return false;
        }
    }
    if (m->n == 0) {
        velo_text_puts("velo: --test: no .velo files to test\n", stderr);
        return false;
    }
    return true;
}

/* `*` and `?` over the whole of @p s. */
static bool
glob_match(const char *g, const char *s)
{
    for (; *g != '\0'; g++, s++) {
        if (*g == '*') {
            for (const char *t = s;; t++) {
                if (glob_match(g + 1, t)) {
                    return true;
                }
                if (*t == '\0') {
                    return false;
                }
            }
        }
        if (*s == '\0' || (*g != '?' && *g != *s)) {
            return false;
        }
    }
    return *s == '\0';
}

/* The import name of module @p mod, as some import in @p program spells it;
 * NULL when nothing imports it. */
static const velo_ast_node_t *
import_of(const velo_ast_node_t *program, uint16_t mod)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && imp->import_from == mod &&
            !imp->derived) {
            return imp;
        }
    }
    return NULL;
}

/* The module that module @p mod imports under the qualifier @p base names
 * (`m` of `m.E`), or -1. */
static int
import_alias_mod(const velo_ast_node_t *program, uint16_t mod,
                 const velo_ast_node_t *base)
{
    if (base == NULL) {
        return -1;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || imp->mod_id != mod || !imp->flag) {
            continue;
        }
        const char *nm = NULL;
        uint32_t nl = 0;
        velo_ast_import_qualifier(imp, &nm, &nl);
        if (nl == base->text_len && memcmp(nm, base->text, nl) == 0) {
            return (int)imp->import_from;
        }
    }
    return -1;
}

/* The builtin error types (the checker's ambient set): `Name(text, code)`. */
static bool
is_ambient_error(const char *n, uint32_t len)
{
    static const char *const k[] = {"IoError", "ValueError", "RefineError",
                                    "EOFError", "StopIteration"};
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (strlen(k[i]) == len && memcmp(k[i], n, len) == 0) {
            return true;
        }
    }
    return false;
}

/* Fill @p tc's error types from its return annotation @p ret: how the runner
 * spells each and its field count. @p imports collects the runner's
 * `from m import E as _velo_eK` lines. False (reported) when one cannot be
 * found. */
static bool
test_errors(const velo_ast_node_t *program, const velo_ast_node_t *decl,
            test_case_t *tc, sbuf_t *imports, int *next_alias)
{
    const velo_ast_node_t *ret = decl->a;
    if (ret == NULL || ret->kind != VELO_AST_ERRUNION_TYPE) {
        return true;
    }
    for (size_t k = 0; k < ret->items.count; k++) {
        const velo_ast_node_t *t = ret->items.items[k];
        if (tc->nerrs == TEST_ERRS_MAX) {
            velo_text_printf(stderr,
                             "velo: --test: '%s.%s' names more than %d "
                             "error types\n",
                             tc->module, tc->task, TEST_ERRS_MAX);
            return false;
        }
        test_err_t *e = &tc->errs[tc->nerrs];
        if (is_ambient_error(t->text, t->text_len)) {
            (void)snprintf(e->spell, sizeof e->spell, "%.*s", (int)t->text_len,
                           t->text);
            e->arity = 2;
            e->ambient = true;
            tc->nerrs++;
            continue;
        }
        /* `m.E` names E in the module the test imports as m; a bare `E`
         * is whatever the test's module sees. */
        bool dotted = t->a != NULL;
        int qual = dotted ? import_alias_mod(program, decl->mod_id, t->a) : -1;
        const velo_ast_node_t *sd = NULL;
        for (size_t i = 0; i < program->items.count && sd == NULL; i++) {
            const velo_ast_node_t *d = program->items.items[i];
            if (d->kind == VELO_AST_STRUCT_DECL && d->text_len == t->text_len &&
                memcmp(d->text, t->text, t->text_len) == 0 &&
                (dotted ? qual >= 0 && d->mod_id == (uint16_t)qual
                        : velo_ast_visible_from(program, decl->mod_id, d))) {
                sd = d;
            }
        }
        const velo_ast_node_t *imp = sd != NULL && sd->mod_id != decl->mod_id
                                         ? import_of(program, sd->mod_id)
                                         : NULL;
        if (sd == NULL || (sd->mod_id != decl->mod_id && imp == NULL)) {
            velo_text_printf(stderr,
                             "velo: --test: cannot find the error type '%.*s' "
                             "of '%s.%s' (name it as its module declares it)\n",
                             (int)t->text_len, t->text, tc->module, tc->task);
            return false;
        }
        (void)snprintf(e->spell, sizeof e->spell, "_velo_e%d", (*next_alias)++);
        e->arity = (int)sd->items.count;
        e->ambient = false;
        if (imp != NULL) {
            sb_printf(imports, "from %.*s import %.*s as %s\n",
                      (int)imp->text_len, imp->text, (int)sd->text_len,
                      sd->text, e->spell);
        } else {
            sb_printf(imports, "from %s import %.*s as %s\n", tc->module,
                      (int)sd->text_len, sd->text, e->spell);
        }
        tc->nerrs++;
    }
    return true;
}

/* The source of a program importing every selected module, with an empty
 * main: what the first load reads to find the tests. */
static void
write_probe(sbuf_t *b, const module_set_t *m)
{
    sb_puts(b, "\"\"\"velo --test: the modules under test.\"\"\"\n\n");
    for (size_t i = 0; i < m->n; i++) {
        sb_printf(b, "import %s\n", m->names[i]);
    }
    sb_puts(b, "\n\ntask main() -> int:\n    \"\"\"Nothing.\"\"\"\n"
               "    return 0\n");
}

/* What runs inside a load's recording check (its types are live), on the
 * merged program; false when it failed (reported). */
typedef bool (*inside_fn_t)(const velo_ast_node_t *program, const char *path,
                            void *ctx);

/* Load @p src as the main module at @p path (@p tests: test mode, else a
 * plain load) and run the recording check, and @p inside (NULL: nothing) in
 * its window. Its diagnostics are reported when @p report, else only when it
 * fails: the second load of the same modules would repeat every note. With
 * @p err a failure is not reported: its first error goes into @p err. */
static bool
load_at(const char *path, const sbuf_t *src, bool report, bool tests,
        inside_fn_t inside, void *ctx, velo_lang_loaded_t *loaded, sbuf_t *err)
{
    const velo_lang_diag_policy_t policy = {0};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        tests
            ? velo_lang_load_tests(path, src->s, src->n, loaded, &diags, &diag)
            : velo_lang_load_source_diags(path, src->s, src->n, loaded, &diags,
                                          &diag);
    bool loaded_ok = rc == VELO_SUCCESS; /* a failed load frees itself */
    bool inside_ok = true;
    if (rc == VELO_SUCCESS) {
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_diags(loaded->merged, &diag, &diags, &policy,
                                       &types);
        if (rc == VELO_SUCCESS && inside != NULL) {
            inside_ok = inside(loaded->merged, path, ctx);
        }
        velo_lang_typeinfo_free(types);
    }
    if (err != NULL && rc != VELO_SUCCESS) {
        const velo_lang_diag_t *first = NULL;
        for (size_t i = 0; first == NULL && i < diags.count; i++) {
            if (diags.items[i].severity == VELO_LANG_SEVERITY_ERROR) {
                first = &diags.items[i];
            }
        }
        if (first != NULL) {
            sb_printf(err, "%s:%u: %s",
                      first->path != NULL ? first->path : path,
                      (unsigned)first->line, first->msg);
        } else {
            sb_printf(err, "%s:%u: %s", diag.path != NULL ? diag.path : path,
                      (unsigned)diag.line, diag.msg);
        }
    } else if (report || rc != VELO_SUCCESS) {
        velo_lang_diag_report(&diags, &policy, path, stderr);
    }
    bool in_list = velo_lang_diag_has_error(&diags);
    velo_lang_diag_list_destroy(&diags);
    if (rc != VELO_SUCCESS) {
        if (err == NULL && !in_list && diag.msg[0] != '\0') {
            velo_lang_diag_print(stderr, diag.path != NULL ? diag.path : path,
                                 VELO_LANG_SEVERITY_ERROR, diag.line, diag.col,
                                 diag.msg);
        }
        if (loaded_ok) {
            velo_lang_loaded_free(loaded);
        }
        return false;
    }
    if (!inside_ok) {
        velo_lang_loaded_free(loaded);
        return false;
    }
    return true;
}

/* load_at for the runner file in @p dir, in test mode. */
static bool
load_runner(const char *dir, const sbuf_t *src, bool report, inside_fn_t inside,
            void *ctx, velo_lang_loaded_t *loaded)
{
    char path[VELO_FILE_PATH_MAX];
    int pn = snprintf(path, sizeof path, "%s%s", dir, RUNNER_FILE);
    if (pn < 0 || (size_t)pn >= sizeof path) {
        velo_text_puts("velo: --test: path too long\n", stderr);
        return false;
    }
    return load_at(path, src, report, true, inside, ctx, loaded, NULL);
}

/* The module the probe @p program imports as @p name, or UINT16_MAX. */
static uint16_t
module_of(const velo_ast_node_t *program, const char *name)
{
    uint16_t mod = UINT16_MAX;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && imp->mod_id == 0 &&
            strlen(name) == imp->text_len &&
            memcmp(imp->text, name, imp->text_len) == 0) {
            mod = imp->import_from;
        }
    }
    return mod;
}

/* A fresh zeroed case at the end of @p out, or NULL (out of memory). */
static test_case_t *
test_list_push(test_list_t *out)
{
    if (out->n == out->cap) {
        size_t cap = out->cap == 0 ? 16 : out->cap * 2;
        test_case_t *grown = realloc(out->v, cap * sizeof *grown);
        if (grown == NULL) {
            return NULL;
        }
        out->v = grown;
        out->cap = cap;
    }
    test_case_t *tc = &out->v[out->n++];
    memset(tc, 0, sizeof *tc);
    return tc;
}

/* The tests of the selected modules, in module then declaration order, kept
 * when @p only (NULL: all) matches `module.task` or `task`. */
static bool
find_tests(const velo_ast_node_t *program, const module_set_t *m,
           const char *only, test_list_t *out, sbuf_t *imports)
{
    int alias = 0;
    for (size_t k = 0; k < m->n; k++) {
        uint16_t mod = module_of(program, m->names[k]);
        for (size_t i = 0; mod != UINT16_MAX && i < program->items.count; i++) {
            const velo_ast_node_t *d = program->items.items[i];
            if (d->kind != VELO_AST_TASK_DECL || d->mod_id != mod ||
                !velo_lang_meta_is_test(d)) {
                continue;
            }
            if (only != NULL) {
                sbuf_t full = {0};
                sb_printf(&full, "%s.%.*s", m->names[k], (int)d->text_len,
                          d->text);
                char *bare = dup_n(d->text, d->text_len);
                bool keep =
                    !full.oom && bare != NULL &&
                    (glob_match(only, full.s) || glob_match(only, bare));
                bool oom = full.oom || bare == NULL;
                free(full.s);
                free(bare);
                if (oom) {
                    velo_text_puts("velo: --test: out of memory\n", stderr);
                    return false;
                }
                if (!keep) {
                    continue;
                }
            }
            test_case_t *tc = test_list_push(out);
            if (tc == NULL) {
                velo_text_puts("velo: --test: out of memory\n", stderr);
                return false;
            }
            tc->module = dup_n(m->names[k], strlen(m->names[k]));
            tc->task = dup_n(d->text, d->text_len);
            const char *p =
                mod < program->nmod_paths ? program->mod_paths[mod] : NULL;
            tc->path = p != NULL ? dup_n(p, strlen(p)) : dup_n("", 0);
            tc->line = (long)d->line;
            const velo_ast_node_t *dl = velo_lang_meta_test_deadline(d);
            /* `deadline=None` opens the test's Domain unbounded. */
            const char *dtext = dl == NULL                  ? TEST_DEADLINE
                                : dl->kind == VELO_AST_NONE ? "None"
                                                            : dl->text;
            size_t dlen = dl != NULL && dl->kind != VELO_AST_NONE
                              ? dl->text_len
                              : strlen(dtext);
            tc->deadline = dup_n(dtext, dlen);
            bool oom = false;
            for (int b = 0; b < BK_N; b++) {
                const velo_ast_node_t *mb =
                    velo_lang_meta_test_memory(d, b == BK_VM);
                if (mb != NULL) {
                    tc->memory[b] = dup_n(mb->text, mb->text_len);
                    oom = oom || tc->memory[b] == NULL;
                }
            }
            if (tc->module == NULL || tc->task == NULL || tc->path == NULL ||
                tc->deadline == NULL || oom) {
                velo_text_puts("velo: --test: out of memory\n", stderr);
                return false;
            }
            if (!test_errors(program, d, tc, imports, &alias)) {
                return false;
            }
        }
    }
    return true;
}

/* Record one broken contract of @p task (module @p name, file @p path) as a
 * failed row on both backends; a second on the same task joins its text. */
static bool
facts_row(test_list_t *out, const char *name, const char *task,
          const char *path, long line, const char *why)
{
    for (size_t i = 0; i < out->n; i++) {
        test_case_t *tc = &out->v[i];
        if (strcmp(tc->module, name) == 0 && strcmp(tc->task, task) == 0) {
            for (int b = 0; b < BK_N; b++) {
                sbuf_t t = {0};
                sb_printf(&t, "%s\n%s", tc->res[b].text, why);
                if (t.oom) {
                    free(t.s);
                    return false;
                }
                free(tc->res[b].text);
                tc->res[b].text = t.s;
            }
            return true;
        }
    }
    test_case_t *tc = test_list_push(out);
    if (tc == NULL) {
        return false;
    }
    tc->module = dup_n(name, strlen(name));
    tc->task = dup_n(task, strlen(task));
    tc->path = dup_n(path, strlen(path));
    tc->line = line;
    bool ok = tc->module != NULL && tc->task != NULL && tc->path != NULL;
    for (int b = 0; b < BK_N; b++) {
        tc->res[b].ran = true;
        tc->res[b].failed = true;
        tc->res[b].line = line;
        tc->res[b].text = dup_n(why, strlen(why));
        ok = ok && tc->res[b].text != NULL;
    }
    return ok;
}

/* The native runner did not build under --both: the VM's results stand, no
 * test ran natively (each is `declined`, so none diverges), and the failed
 * build is one failing row `native.build` in @p out. */
static bool
native_build_failed(test_list_t *t, test_list_t *out)
{
    static const char why[] =
        "the native runner did not build (its messages are on stderr)";
    for (size_t i = 0; i < t->n; i++) {
        test_result_t *r = &t->v[i].res[BK_NATIVE];
        if (r->declined) {
            continue; /* keeps its own --why-not-native line */
        }
        r->declined = true;
        r->text = dup_n(why, sizeof why - 1);
    }
    return facts_row(out, "native", "build", RUNNER_FILE, 1, why);
}

/* One selected module's `@facts` check (DEC-TEST-43): the module is loaded
 * as the main module, in test mode for an `x_test`, so its contracts are
 * judged as a build of it judges them; a module with no `main` gets one. */
typedef struct {
    const char *name;
    const char *path;
    bool added_main;
    bool needs_main; /* out: the module has no `main` */
    bool oom;
    test_list_t *out;
} facts_req_t;

/* Does @p program's main module declare the task `main`? */
static bool
has_main(const velo_ast_node_t *program)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d != NULL && d->kind == VELO_AST_TASK_DECL && d->mod_id == 0 &&
            d->text_len == 4 && memcmp(d->text, "main", 4) == 0) {
            return true;
        }
    }
    return false;
}

/* One broken contract, from velo_lang_facts_check_each, as its task's row. */
static void
facts_failed(void *ctx, const char *task, const char *fact, const char *why,
             uint32_t line)
{
    facts_req_t *fr = ctx;
    sbuf_t label = {0};
    sbuf_t text = {0};
    sb_printf(&label, "%s @facts", task);
    sb_printf(&text, "@facts[%s] does not hold for '%s': %s", fact, task, why);
    fr->oom =
        fr->oom || label.oom || text.oom ||
        !facts_row(fr->out, fr->name, label.s, fr->path, (long)line, text.s);
    free(label.s);
    free(text.s);
}

/* Does @p program's main module import a `main` (by name, or a wildcard
 * over a module declaring one)? Then the module has its entry already. */
static bool
imports_main(const velo_ast_node_t *program)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp == NULL || imp->kind != VELO_AST_IMPORT || imp->mod_id != 0 ||
            imp->flag) {
            continue;
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *it = imp->items.items[k];
            const velo_ast_node_t *local = it->a != NULL ? it->a : it;
            if (local->text_len == 4 && memcmp(local->text, "main", 4) == 0) {
                return true;
            }
        }
        for (size_t j = 0; imp->items.count == 0 && j < program->items.count;
             j++) {
            const velo_ast_node_t *d = program->items.items[j];
            if (d != NULL && d->kind == VELO_AST_TASK_DECL &&
                d->mod_id == imp->import_from && d->text_len == 4 &&
                memcmp(d->text, "main", 4) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* Check @p program's contracts inside its recording check: each broken one
 * joins its task's failing row `<module>.<task> @facts`. */
static bool
check_facts(const velo_ast_node_t *program, const char *path, void *ctx)
{
    facts_req_t *fr = ctx;
    if (!fr->added_main && !has_main(program) && !imports_main(program)) {
        fr->needs_main = true;
        return true;
    }
    fr->path = path;
    size_t bad =
        velo_lang_facts_check_each(program, path, NULL, facts_failed, fr);
    if (bad == (size_t)-1) {
        velo_text_puts("velo: --test: the @facts contracts could not be "
                       "checked (out of memory, or no temporary file)\n",
                       stderr);
        fr->oom = true;
        return false;
    }
    if (fr->oom) {
        velo_text_puts("velo: --test: out of memory\n", stderr);
        return false;
    }
    return true;
}

/* Read @p path whole into @p out; false (reported) when it cannot. */
static bool
read_source(const char *path, sbuf_t *out)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        velo_text_printf(stderr, "velo: --test: cannot read '%s'\n", path);
        return false;
    }
    char buf[4096];
    size_t got = sizeof buf;
    while (got == sizeof buf) {
        got = fread(buf, 1, sizeof buf, f);
        sb_putn(out, buf, got);
    }
    bool ok = !ferror(f) && !out->oom;
    (void)fclose(f);
    if (!ok) {
        velo_text_printf(stderr, "velo: --test: cannot read '%s'\n", path);
    }
    return ok;
}

/* The `@facts` rows of selected module @p k of @p m, into @p out. A module
 * that does not load as a program (an imported `main`, one that is no entry)
 * is one failing row `<module>.@facts` naming the first error; false only
 * when out of memory or unreadable (reported). */
static bool
module_facts(const module_set_t *m, size_t k, test_list_t *out)
{
    char path[VELO_FILE_PATH_MAX];
    int pn = snprintf(path, sizeof path, "%s%s.velo", m->dir, m->names[k]);
    if (pn < 0 || (size_t)pn >= sizeof path) {
        velo_text_puts("velo: --test: path too long\n", stderr);
        return false;
    }
    sbuf_t src = {0};
    sbuf_t err = {0};
    facts_req_t fr = {m->names[k], path, false, false, false, out};
    bool tests = ends_with(m->names[k], "_test");
    velo_lang_loaded_t loaded = {0};
    if (!read_source(path, &src)) {
        free(src.s);
        return false;
    }
    bool loaded_ok =
        load_at(path, &src, false, tests, check_facts, &fr, &loaded, &err);
    if (loaded_ok) {
        velo_lang_loaded_free(&loaded);
    }
    if (loaded_ok && fr.needs_main) {
        /* A library is judged as the program it would be with a main:
         * without one the C backend compiles nothing of it. */
        sb_puts(&src, "\n\ntask main() -> int:\n"
                      "    \"\"\"velo --test: the module as a program.\"\"\"\n"
                      "    return 0\n");
        fr.added_main = true;
        loaded_ok = !src.oom && load_at(path, &src, false, tests, check_facts,
                                        &fr, &loaded, &err);
        if (loaded_ok) {
            velo_lang_loaded_free(&loaded);
        }
    }
    bool ok = !src.oom && !fr.oom && !err.oom;
    if (ok && !loaded_ok) {
        sbuf_t why = {0};
        sb_printf(&why, "the contracts could not be checked: %s",
                  err.s != NULL ? err.s : "the module does not load");
        /* No task to point at: the module's first line; the reason names
         * where it failed, when known. */
        ok = !why.oom && facts_row(out, m->names[k], "@facts", path, 1, why.s);
        free(why.s);
    }
    if (!ok && !fr.oom) { /* check_facts reported its own */
        velo_text_puts("velo: --test: out of memory\n", stderr);
    }
    free(src.s);
    free(err.s);
    return ok;
}

/* The budget fault's text for @p spell, a `@test[memory=]` size literal,
 * into @p out (@p cap bytes); false when it is unbounded (0). */
static bool
budget_text(const char *spell, char *out, size_t cap)
{
    int64_t bytes = 0;
    char size[32];
    if (spell == NULL ||
        !velo_lang_parse_int_literal(spell, strlen(spell), &bytes) ||
        bytes == 0) {
        return false;
    }
    velo_lang_size_text(bytes, size, sizeof size);
    (void)snprintf(out, cap, VELO_LANG_FAULT_MEMORY_BUDGET_FMT, size);
    return true;
}

/* The runner for backend @p bk: every test (@p sel NULL), or those @p sel
 * marks, a child of its own isolating Domain bounded by the test's deadline
 * and that backend's memory budget; records go to the stdout `main` started
 * with, a test's own output to stderr. Only the Domain's own expiry fails the
 * child with VELO_ERROR_DEADLINE at line 0 (DEC-TEST-37); an inner Domain's
 * reaches the test as a fault at a line. A budget fault (code 5, or a
 * nested join's runtime fault carrying it as its tail) whose text ends in the
 * test's own budget's is that budget's: budgets chain, so an inner one with
 * the same limit refuses only what the test's would. */
static void
write_runner(sbuf_t *b, const module_set_t *m, const test_list_t *t,
             const bool *sel, const sbuf_t *imports, int bk)
{
    sb_puts(b, "\"\"\"velo --test: the runner velo wrote.\"\"\"\n\n");
    sb_puts(b, "from datetime import monotonic_ns as _velo_now\n");
    for (size_t i = 0; i < m->n; i++) {
        sb_printf(b, "import %s\n", m->names[i]);
    }
    if (imports->n > 0) {
        sb_puts(b, imports->s);
    }
    sb_puts(b,
            "\n\ntask _velo_rec(rep: File, i: int, verdict: str, line: int, "
            "text: str, t0: int) -> None:\n"
            "    \"\"\"One record: index, verdict, ms, line, text.\"\"\"\n"
            "    ms = (_velo_now() - t0) // 1000000\n"
            "    t = text.replace(\"\\\\\", \"\\\\\\\\\").replace(\"\\n\", "
            "\"\\\\n\").replace(\"\\t\", \"\\\\t\")\n"
            "    write(rep, str(i) + \"\\t\" + verdict + \"\\t\" + str(ms) + "
            "\"\\t\" + str(line) + \"\\t\" + t + \"\\n\")\n");
    sb_printf(b,
              "\n\ntask _velo_at(code: int, line: int) -> str:\n"
              "    \"\"\"A budget fault's own allocation line, when it has "
              "one.\"\"\"\n"
              "    if code == %d and line > 0 and %s:\n"
              "        return \" (allocation at line \" + str(line) + "
              "\", in the module that allocated)\"\n"
              "    return \"\"\n",
              VELO_ERROR_MEMORY_BUDGET, m->one_backend ? "True" : "False");
    for (size_t i = 0; i < t->n; i++) {
        const test_case_t *tc = &t->v[i];
        if (sel != NULL && !sel[i]) {
            continue;
        }
        char spent[96];
        bool budget = budget_text(tc->memory[bk], spent, sizeof spent);
        sb_printf(b,
                  "\n\ntask _velo_t%zu(rep: File) -> None:\n"
                  "    \"\"\"%s.%s\"\"\"\n"
                  "    t0 = _velo_now()\n"
                  "    with Domain(%s%s%s, isolate=True) as d:\n"
                  "        h = spawn %s.%s() inside d\n"
                  "        r = await h ! TaskFault\n"
                  "        match r:\n"
                  "            case TaskFault(_, text, code, line, _):\n"
                  "                if code == %d and line == 0:\n"
                  "                    _velo_rec(rep, %zu, \"fail\", %ld, "
                  "\"the test's deadline %s expired\", t0)\n",
                  i, tc->module, tc->task, tc->deadline,
                  budget ? ", memory=" : "", budget ? tc->memory[bk] : "",
                  tc->module, tc->task, VELO_ERROR_DEADLINE, i, tc->line,
                  tc->deadline);
        if (budget) {
            sb_printf(b,
                      "                elif (code == %d or code == %d) and "
                      "text.endswith(\"%s\"):\n"
                      "                    _velo_rec(rep, %zu, \"fail\", %ld, "
                      "\"the test's memory budget %s is spent\" + "
                      "_velo_at(code, line), t0)\n",
                      VELO_ERROR_MEMORY_BUDGET, VELO_ERROR_LANG_RUNTIME, spent,
                      i, tc->line, tc->memory[bk]);
        }
        sb_printf(b,
                  "                else:\n"
                  "                    _velo_rec(rep, %zu, \"fail\", line, "
                  "text, t0)\n",
                  i);
        for (int k = 0; k < tc->nerrs; k++) {
            const test_err_t *e = &tc->errs[k];
            sb_printf(b, "            case %s(", e->spell);
            for (int f = 0; f < e->arity; f++) {
                sb_printf(b, "%s_velo_f%d", f > 0 ? ", " : "", f);
            }
            sb_puts(b, "):\n");
            if (e->ambient) {
                sb_printf(b,
                          "                _velo_rec(rep, %zu, \"error\", 0, "
                          "\"%s(\\\"\" + _velo_f0 + \"\\\", \" + "
                          "str(_velo_f1) + \")\", t0)\n",
                          i, e->spell);
            } else {
                sb_printf(b,
                          "                _velo_rec(rep, %zu, \"error\", 0, "
                          "str(%s(",
                          i, e->spell);
                for (int f = 0; f < e->arity; f++) {
                    sb_printf(b, "%s_velo_f%d", f > 0 ? ", " : "", f);
                }
                sb_puts(b, ")), t0)\n");
            }
        }
        sb_printf(b,
                  "            case _:\n"
                  "                _velo_rec(rep, %zu, \"ok\", 0, \"\", t0)\n",
                  i);
    }
    sb_puts(b, "\n\ntask main() -> int:\n"
               "    \"\"\"Each test in its own isolating Domain.\"\"\"\n"
               "    rep = stdout()\n"
               "    set_stdout(stderr())\n");
    for (size_t i = 0; i < t->n; i++) {
        if (sel == NULL || sel[i]) {
            sb_printf(b, "    _velo_t%zu(rep)\n", i);
        }
    }
    sb_puts(b, "    set_stdout(rep)\n    return 0\n");
}

/* Undo the runner's escapes (`\\`, `\n`, `\t`) in place. */
static void
unescape(char *s)
{
    char *w = s;
    for (const char *r = s; *r != '\0'; r++) {
        if (*r == '\\' && r[1] != '\0') {
            r++;
            char c = *r;
            if (c == 'n') {
                c = '\n';
            } else if (c == 't') {
                c = '\t';
            }
            *w++ = c;
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
}

/* Read the records in @p buf into @p t's results on backend @p bk. */
static void
read_records(char *buf, test_list_t *t, int bk)
{
    for (char *line = buf; line != NULL && *line != '\0';) {
        char *nl = strchr(line, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        char *f[5] = {0};
        f[0] = line;
        for (int k = 1; k < 5 && f[k - 1] != NULL; k++) {
            char *tab = strchr(f[k - 1], '\t');
            if (tab != NULL) {
                *tab = '\0';
                f[k] = tab + 1;
            }
        }
        if (f[4] != NULL) {
            unsigned long i = strtoul(f[0], NULL, 10);
            if (i < t->n && !t->v[i].res[bk].ran) {
                test_result_t *r = &t->v[i].res[bk];
                r->ran = true;
                r->failed = strcmp(f[1], "ok") != 0;
                r->is_error = strcmp(f[1], "error") == 0;
                r->ms = strtoll(f[2], NULL, 10);
                r->line = strtol(f[3], NULL, 10);
                unescape(f[4]);
                r->text = dup_n(f[4], strlen(f[4]));
            }
        }
        line = nl != NULL ? nl + 1 : NULL;
    }
}

/* Read the records @p cap holds into @p t's results on backend @p bk. */
static void
read_capture(FILE *cap, test_list_t *t, int bk)
{
    long size = fseek(cap, 0, SEEK_END) == 0 ? ftell(cap) : -1;
    char *buf = size >= 0 ? malloc((size_t)size + 1) : NULL;
    if (buf != NULL && fseek(cap, 0, SEEK_SET) == 0) {
        size_t got = fread(buf, 1, (size_t)size, cap);
        buf[got] = '\0';
        read_records(buf, t, bk);
    }
    free(buf);
}

/* A run on @p bk that ended before its last record: the test that ended it
 * (exit, a fault its Domain does not contain) is the first that should have
 * run and has none, and it is named, never the runner's own line. */
static void
report_ended(const test_list_t *t, int bk, const char *why)
{
    const char *name = bk == BK_VM ? "" : " natively";
    for (size_t at = 0; at < t->n; at++) {
        const test_result_t *r = &t->v[at].res[bk];
        if (!r->ran && !r->declined) {
            velo_text_printf(stderr,
                             "velo: --test: %s.%s ended the run%s: %s\n",
                             t->v[at].module, t->v[at].task, name, why);
            return;
        }
    }
    velo_text_printf(stderr, "velo: --test: the run ended%s: %s\n", name, why);
}

/* Every program a test run starts (the native runner, a child a test spawns)
 * runs in virtual time too. Set once, before any run or thread, and never
 * unset: velo read its own environment at the CLI parse. */
static void
set_virtual_time_env(void)
{
#if defined(_WIN32)
    (void)_putenv_s("VELO_VIRTUAL_TIME", "1");
#else
    (void)setenv("VELO_VIRTUAL_TIME", "1", 1);
#endif
}

/* Every program a test run starts (the native runner first) logs by
 * run_vm's rule: an executable's driver reads VELO_LOG_LEVEL, so a contained
 * fault's warning, which the report already names, stays off its stderr
 * unless --verbose asked for debug. Set once, before any run or thread, and
 * never unset; a child a test spawns inherits it too (as VELO_VIRTUAL_TIME). */
static void
set_runner_log_env(void)
{
    const char *name = "error"; /* info and warning too */
    switch (g_velo_log_level) {
    case VELO_LOG_LEVEL_DEBUG:
        name = "debug";
        break;
    case VELO_LOG_LEVEL_CRITICAL:
        name = "critical";
        break;
    case VELO_LOG_LEVEL_FATAL:
        name = "fatal";
        break;
    default:
        break;
    }
#if defined(_WIN32)
    (void)_putenv_s("VELO_LOG_LEVEL", name);
#else
    (void)setenv("VELO_LOG_LEVEL", name, 1);
#endif
}

/* Every program a test run starts (the native runner first) hashes as velo
 * does: VELO_HASH names velo's level (--hash, else the variable, else the
 * default), and --hash-seed reaches it as VELO_HASH_SEED; an inherited
 * VELO_HASH_SEED already is velo's. VELO_PROFILE names velo's profile
 * (velo/profile.h). Set once, before any run or thread. */
static void
set_runner_hash_env(const CliConfig *cli)
{
    static const char *const words[] = {"fast", "process", "container"};
    int32_t level = velo_hash_state.level;
    const char *word = level >= 0 && level <= 2 ? words[level] : "process";
#if defined(_WIN32)
    (void)_putenv_s("VELO_HASH", word);
    (void)_putenv_s("VELO_PROFILE", velo_profile_name(velo_profile_current()));
    if (cli->hash_seed_given) {
        (void)_putenv_s("VELO_HASH_SEED", cli->hash_seed);
    }
#else
    (void)setenv("VELO_HASH", word, 1);
    (void)setenv("VELO_PROFILE", velo_profile_name(velo_profile_current()), 1);
    if (cli->hash_seed_given) {
        (void)setenv("VELO_HASH_SEED", cli->hash_seed, 1);
    }
#endif
}

/* Run the runner on the VM, its records captured; false when it could not
 * start (reported). */
static bool
run_vm(const velo_lang_loaded_t *loaded, test_list_t *t)
{
    FILE *cap = velo_lang_scratch_file();
    if (cap == NULL) {
        velo_text_puts("velo: --test: cannot open a capture file\n", stderr);
        return false;
    }
    FILE *prev = velo_lang_set_print_stream(cap);
    /* The report names every failed test; the runtime's warning for each
     * contained fault would repeat it at the runner's own line, so it is kept
     * only at the debug level (--verbose). */
    velo_log_level_t level = g_velo_log_level;
    if (level == VELO_LOG_LEVEL_INFO || level == VELO_LOG_LEVEL_WARNING) {
        g_velo_log_level = VELO_LOG_LEVEL_ERROR;
    }
    velo_lang_cell_t result = velo_lang_cell_none();
    velo_lang_type_kind_t kind = VELO_LT_NONE;
    velo_lang_eval_diag_t diag = {0};
    /* Tests run in virtual time (DEC-TEST-13): a sleep costs nothing and a
     * test's ms are the time it asked for. */
    velo_clock_set_virtual(true);
    velo_error_code_t rc =
        velo_lang_run_vm(loaded->merged, "main", &result, &kind, &diag);
    velo_clock_set_virtual(false);
    (void)velo_lang_set_print_stream(prev);
    g_velo_log_level = level;
    /* A test's exit() asked the whole run to stop; that run is over, and a
     * load after it (--both's native build) must not see the request. */
    velo_stop_signal_exit_clear();
    read_capture(cap, t, BK_VM);
    (void)fclose(cap);
    if (rc != VELO_SUCCESS) {
        report_ended(t, BK_VM,
                     diag.msg[0] != '\0' ? diag.msg : "a runtime error");
    }
    return true;
}

#if defined(_MSC_VER) || !defined(_WIN32)

/* The JSON string value of @p key in the one-line object @p rec, unescaped
 * into @p out (truncated to @p cap); false when it has none. */
static bool
json_field(const char *rec, const char *key, char *out, size_t cap)
{
    char pat[32];
    (void)snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(rec, pat);
    if (p == NULL || cap == 0) {
        return false;
    }
    p += strlen(pat);
    size_t n = 0;
    if (*p != '"') {
        /* a number or null: its bare text */
        while (*p != '\0' && *p != ',' && *p != '}' && n + 1 < cap) {
            out[n++] = *p++;
        }
        out[n] = '\0';
        return strcmp(out, "null") != 0;
    }
    for (p++; *p != '\0' && *p != '"' && n + 1 < cap; p++) {
        if (*p == '\\' && p[1] != '\0') {
            p++;
            char c = *p;
            if (c == 'n' || c == 't') {
                c = ' ';
            }
            out[n++] = c;
        } else {
            out[n++] = *p;
        }
    }
    out[n] = '\0';
    return true;
}

/* The `--why-not-native` line of the decline @p report holds: the first
 * decline inside the modules under test (the runner is module 0), else the
 * first; @p fallback when it holds none. */
static char *
decline_line(FILE *report, const char *fallback)
{
    char rec[2048];
    char pick[2048] = "";
    if (fseek(report, 0, SEEK_SET) == 0) {
        while (fgets(rec, sizeof rec, report) != NULL) {
            char mod[16];
            bool ours = json_field(rec, "mod", mod, sizeof mod) &&
                        strcmp(mod, "0") != 0;
            if (pick[0] == '\0' || ours) {
                memcpy(pick, rec, sizeof rec);
            }
            if (ours) {
                break;
            }
        }
    }
    char decl[256] = "?";
    char line[16] = "";
    char msg[1024] = "";
    char gf[128] = "";
    char gl[16] = "";
    if (pick[0] == '\0' || !json_field(pick, "message", msg, sizeof msg)) {
        return dup_n(fallback, strlen(fallback));
    }
    (void)json_field(pick, "decl", decl, sizeof decl);
    bool at = json_field(pick, "line", line, sizeof line);
    (void)json_field(pick, "gate_file", gf, sizeof gf);
    (void)json_field(pick, "gate_line", gl, sizeof gl);
    sbuf_t b = {0};
    sb_printf(&b, "decline: %s%s%s: %s (%s:%s)", decl, at ? "@" : "",
              at ? line : "", msg, gf, gl);
    return b.oom ? NULL : b.s;
}

/* Run the executable @p exe with its stdout into @p cap: its exit status
 * (*@p crashed: an NTSTATUS, on Windows), or -1 with *@p sig the signal that
 * ended it (0: it could not start). */
static int
run_exe_captured(const char *exe, FILE *cap, int *sig, bool *crashed)
{
    *sig = 0;
    *crashed = false;
    fflush(stdout);
    fflush(stderr);
#if defined(_MSC_VER)
    int saved = _dup(1);
    if (saved < 0) {
        return -1;
    }
    if (_dup2(_fileno(cap), 1) != 0) {
        _close(saved);
        return -1;
    }
    const char *const argv[] = {exe, NULL};
    intptr_t code = _spawnv(_P_WAIT, exe, argv);
    int restored = _dup2(saved, 1);
    _close(saved);
    if (restored != 0 || code == -1) {
        return -1;
    }
    /* A crash is its NTSTATUS, negative as an int: an exit status, never a
     * failure to start. */
    *crashed = (int)code < 0;
    return (int)code;
#else
    pid_t pid = fork();
    if (pid == 0) {
        if (dup2(fileno(cap), 1) < 0) {
            _exit(127);
        }
        char *const argv[] = {(char *)exe, NULL};
        execv(exe, argv);
        _exit(127);
    }
    if (pid < 0) {
        return -1;
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    if (WIFSIGNALED(st)) {
        *sig = WTERMSIG(st);
        return -1;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
}

/* Write, check and build the runner of the tests @p sel marks into @p exe.
 * 0 built; 2 the C backend declined it, *@p why its --why-not-native line
 * (NULL on OOM); 1 failed (reported). */
static int
build_native(const module_set_t *m, const test_list_t *t, const bool *sel,
             const sbuf_t *imports, const char *exe, char **why)
{
    sbuf_t src = {0};
    write_runner(&src, m, t, sel, imports, BK_NATIVE);
    if (src.oom) {
        free(src.s);
        velo_text_puts("velo: --test: out of memory\n", stderr);
        return 1;
    }
    velo_lang_loaded_t loaded = {0};
    if (!load_runner(m->dir, &src, false, NULL, NULL, &loaded)) {
        free(src.s);
        return 1;
    }
    free(src.s);
    FILE *declines = velo_lang_scratch_file();
    if (declines == NULL) {
        velo_lang_loaded_free(&loaded);
        velo_text_puts("velo: --test: cannot open a capture file\n", stderr);
        return 1;
    }
    /* The runner hashes and runs under velo's profile: set_runner_hash_env. */
    int rc = emit_exe_build(&loaded, RUNNER_FILE, false, -1, -1, exe, "--test",
                            declines);
    velo_lang_loaded_free(&loaded);
    if (rc == 2) {
        *why = decline_line(declines, "the C backend declined");
    }
    (void)fclose(declines);
    return rc;
}

/* Classify each test @p sel marks on its own: one the C backend declines is
 * `declined`, with its --why-not-native line, and leaves @p sel. False on a
 * failure (reported). */
static bool
classify_declines(const module_set_t *m, test_list_t *t, bool *sel,
                  const sbuf_t *imports)
{
    bool *one = calloc(t->n + 1, sizeof *one);
    if (one == NULL) {
        velo_text_puts("velo: --test: out of memory\n", stderr);
        return false;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < t->n; i++) {
        if (!sel[i]) {
            continue;
        }
        FILE *report = velo_lang_scratch_file();
        if (report == NULL) {
            velo_text_puts("velo: --test: cannot open a capture file\n",
                           stderr);
            ok = false;
            break;
        }
        memset(one, 0, t->n * sizeof *one);
        one[i] = true;
        sbuf_t src = {0};
        write_runner(&src, m, t, one, imports, BK_NATIVE);
        velo_lang_loaded_t loaded = {0};
        if (src.oom) {
            velo_text_puts("velo: --test: out of memory\n", stderr);
            ok = false;
        } else if (!load_runner(m->dir, &src, false, NULL, NULL, &loaded)) {
            ok = false;
        } else {
            FILE *c = velo_lang_scratch_file();
            velo_lang_eval_diag_t diag = {0};
            velo_lang_codegen_decline_report_set_stream(report, RUNNER_FILE);
            velo_lang_codegen_decline_report_mods(true);
            bool native =
                c != NULL &&
                velo_lang_codegen_c(loaded.merged, c, &diag) == VELO_SUCCESS;
            velo_lang_codegen_decline_report_close();
            if (c != NULL) {
                (void)fclose(c);
            }
            velo_lang_loaded_free(&loaded);
            if (!native) {
                test_result_t *r = &t->v[i].res[BK_NATIVE];
                r->declined = true;
                r->text = decline_line(report, diag.msg[0] != '\0'
                                                   ? diag.msg
                                                   : "the C backend declined");
                sel[i] = false;
            }
        }
        free(src.s);
        (void)fclose(report);
    }
    free(one);
    return ok;
}

/* Mark every test @p sel holds declined natively, for @p why (NULL: kept
 * as "", the verdict still stands). */
static void
mark_declined(test_list_t *t, const bool *sel, const char *why)
{
    for (size_t i = 0; i < t->n; i++) {
        if (sel[i]) {
            t->v[i].res[BK_NATIVE].declined = true;
            t->v[i].res[BK_NATIVE].text =
                why != NULL ? dup_n(why, strlen(why)) : NULL;
        }
    }
}

/* Run @p exe with its stdout captured as the native records. False when it
 * could not run (reported). */
static bool
run_native_exe(const char *exe, test_list_t *t)
{
    FILE *cap = velo_lang_scratch_file();
    if (cap == NULL) {
        velo_text_puts("velo: --test: cannot open a capture file\n", stderr);
        return false;
    }
    int sig = 0;
    bool crashed = false;
    int code = run_exe_captured(exe, cap, &sig, &crashed);
    read_capture(cap, t, BK_NATIVE);
    (void)fclose(cap);
    if (code < 0 && sig == 0) {
        velo_text_printf(
            stderr, "velo: --test: cannot run the test executable %s\n", exe);
        return false;
    }
    if (code != 0) {
        char why[64];
        if (crashed) {
            (void)snprintf(why, sizeof why, "exit status 0x%08X",
                           (unsigned)code);
        } else {
            (void)snprintf(why, sizeof why, "%s %d",
                           sig != 0 ? "signal" : "exit status",
                           sig != 0 ? sig : code);
        }
        report_ended(t, BK_NATIVE, why);
    }
    return true;
}

/* Run the tests natively: the runner is built into an executable and run,
 * its records read from its stdout. A runner the C backend declines is
 * split: each test it declines alone is `declined`, the rest run. False when
 * the run failed (reported). A runner that did not build or load (the
 * messages already reported) sets *@p build_failed and is no failure here:
 * the caller decides what the VM's results are worth beside it. */
static bool
run_native(const module_set_t *m, test_list_t *t, const sbuf_t *imports,
           bool *build_failed)
{
    char cpath[VELO_FILE_PATH_MAX];
    FILE *reserve = emit_tmpfile(cpath, sizeof cpath, "--test");
    if (reserve == NULL) {
        return false;
    }
    (void)fclose(reserve);
    /* The executable is named after the reserved `.c` file, so it is
     * unique too. */
    char exe[VELO_FILE_PATH_MAX];
    size_t clen = strlen(cpath);
#if defined(_WIN32)
    int en = snprintf(exe, sizeof exe, "%.*s.exe", (int)(clen - 2), cpath);
#else
    int en = snprintf(exe, sizeof exe, "%.*s", (int)(clen - 2), cpath);
#endif
    const size_t n = t->n; /* the tests; sel has one flag each */
    bool *sel = malloc((n + 1) * sizeof *sel);
    char *why = NULL;
    bool ok = en > 0 && (size_t)en < sizeof exe && sel != NULL;
    if (!ok) {
        velo_text_puts(sel == NULL ? "velo: --test: out of memory\n"
                                   : "velo: --test: temp path too long\n",
                       stderr);
    }
    int rc = 1;
    if (ok) {
        for (size_t i = 0; i < n; i++) {
            sel[i] = true;
        }
        rc = build_native(m, t, sel, imports, exe, &why);
    }
    if (rc == 2) {
        ok = classify_declines(m, t, sel, imports);
        size_t left = 0;
        for (size_t i = 0; ok && i < n; i++) {
            left += sel[i] ? 1 : 0;
        }
        free(why);
        why = NULL;
        rc = ok && left > 0 ? build_native(m, t, sel, imports, exe, &why) : -1;
        if (rc == 2) {
            /* each lowers alone but not together: all of them decline */
            mark_declined(t, sel, why);
            rc = -1;
        }
    }
    if (rc == 0) {
        ok = run_native_exe(exe, t);
        (void)remove(exe);
    } else if (rc == 1 && ok) {
        *build_failed = true;
    } else if (rc == 1) {
        ok = false;
    }
    free(why);
    free(sel);
    (void)remove(cpath);
    return ok;
}

#else /* MinGW-built velo */

static bool
run_native(const module_set_t *m, test_list_t *t, const sbuf_t *imports,
           bool *build_failed)
{
    (void)m;
    (void)t;
    (void)imports;
    (void)build_failed;
    velo_text_puts("velo: --test --native needs a POSIX or an MSVC build of "
                   "velo (it builds the runner as --emit-exe does)\n",
                   stderr);
    return false;
}

#endif

/* @p s as a JSON string. */
static void
json_str(FILE *out, const char *s, size_t n)
{
    velo_text_putc('"', out);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            velo_text_putc('\\', out);
            velo_text_putc((int)c, out);
        } else if (c == '\n') {
            velo_text_puts("\\n", out);
        } else if (c == '\t') {
            velo_text_puts("\\t", out);
        } else if (c < 0x20) {
            velo_text_printf(out, "\\u%04x", c);
        } else {
            velo_text_putc((int)c, out);
        }
    }
    velo_text_putc('"', out);
}

/* The parts of a failed comparison's text: the head line, and the `left:`
 * and `right:` renderings when it has them (docs/lang ref-02). */
typedef struct {
    const char *head;
    size_t head_n;
    const char *left;
    size_t left_n;
    const char *right;
    size_t right_n;
} fault_parts_t;

static fault_parts_t
fault_parts(const char *text)
{
    static const char k_left[] = "\n  left:  ";
    static const char k_right[] = "\n  right: ";
    fault_parts_t fp = {text, strlen(text), NULL, 0, NULL, 0};
    const char *l = strstr(text, k_left);
    const char *r = NULL;
    for (const char *p = l != NULL ? strstr(l, k_right) : NULL; p != NULL;
         p = strstr(p + 1, k_right)) {
        r = p;
    }
    if (l != NULL && r != NULL) {
        fp.head_n = (size_t)(l - text);
        fp.left = l + sizeof k_left - 1;
        fp.left_n = (size_t)(r - fp.left);
        fp.right = r + sizeof k_right - 1;
        fp.right_n = strlen(fp.right);
    }
    return fp;
}

/* Which backends a run asked for. */
typedef enum { RUN_VM, RUN_NATIVE, RUN_BOTH } run_mode_t;

/* @p r's text; "" when it could not be kept (the verdict still stands). */
static const char *
text_of(const test_result_t *r)
{
    return r->text != NULL ? r->text : "";
}

/* Did @p r fail? A declined test did not run, so it did not. */
static bool
result_bad(const test_result_t *r)
{
    return !r->declined && (!r->ran || r->failed);
}

static const char *
verdict_of(const test_result_t *r)
{
    return r->declined ? "declined" : result_bad(r) ? "fail" : "ok";
}

/* Did the two backends disagree on @p tc: its verdict, the kind of failure,
 * its line or its text? A native decline is no disagreement. */
static bool
diverged(const test_case_t *tc)
{
    const test_result_t *v = &tc->res[BK_VM];
    const test_result_t *n = &tc->res[BK_NATIVE];
    if (n->declined) {
        return false;
    }
    if (result_bad(v) != result_bad(n)) {
        return true;
    }
    return result_bad(v) &&
           (v->ran != n->ran || v->is_error != n->is_error ||
            v->line != n->line || strcmp(text_of(v), text_of(n)) != 0);
}

/* The result a report reads first: the VM's, unless only native ran. */
static const test_result_t *
primary(const test_case_t *tc, run_mode_t mode)
{
    return &tc->res[mode == RUN_NATIVE ? BK_NATIVE : BK_VM];
}

/* The counts a summary reports. */
typedef struct {
    size_t failed;
    size_t diverged;
    size_t declined;
    long long ms;
} tally_t;

static tally_t
tally(const test_list_t *t, run_mode_t mode)
{
    tally_t c = {0, 0, 0, 0};
    for (size_t i = 0; i < t->n; i++) {
        const test_case_t *tc = &t->v[i];
        const test_result_t *r = primary(tc, mode);
        c.ms += r->ms;
        if (mode != RUN_VM && tc->res[BK_NATIVE].declined) {
            c.declined++;
        }
        if (mode == RUN_BOTH && diverged(tc)) {
            c.diverged++;
        } else if (result_bad(r)) {
            c.failed++;
        }
    }
    return c;
}

/* @p r's failure, as JSON fields whose names start with @p pre. */
static void
json_detail(const test_case_t *tc, const test_result_t *r, const char *pre)
{
    if (r->declined) {
        velo_text_printf(stdout, ",\"%swhy\":", pre);
        json_str(stdout, text_of(r), strlen(text_of(r)));
    } else if (!r->ran) {
        velo_text_printf(stdout,
                         ",\"%stext\":\"did not finish: the run ended "
                         "first\"",
                         pre);
    } else if (r->is_error) {
        velo_text_printf(stdout, ",\"%serror\":", pre);
        json_str(stdout, text_of(r), strlen(text_of(r)));
    } else if (r->failed) {
        fault_parts_t fp = fault_parts(text_of(r));
        sbuf_t at = {0};
        sb_printf(&at, "%s:%ld", tc->path, r->line);
        velo_text_printf(stdout, ",\"%sat\":", pre);
        json_str(stdout, at.oom ? "" : at.s, at.oom ? 0 : at.n);
        free(at.s);
        velo_text_printf(stdout, ",\"%stext\":", pre);
        json_str(stdout, fp.head, fp.head_n);
        if (fp.left != NULL) {
            velo_text_printf(stdout, ",\"%sleft\":", pre);
            json_str(stdout, fp.left, fp.left_n);
            velo_text_printf(stdout, ",\"%sright\":", pre);
            json_str(stdout, fp.right, fp.right_n);
        }
    }
}

static void
report_json(const test_list_t *t, run_mode_t mode)
{
    for (size_t i = 0; i < t->n; i++) {
        const test_case_t *tc = &t->v[i];
        const test_result_t *r = primary(tc, mode);
        sbuf_t name = {0};
        sb_printf(&name, "%s.%s", tc->module, tc->task);
        velo_text_puts("{\"test\":", stdout);
        json_str(stdout, name.oom ? "" : name.s, name.oom ? 0 : name.n);
        free(name.s);
        if (mode != RUN_NATIVE) {
            velo_text_printf(stdout, ",\"vm\":\"%s\"",
                             verdict_of(&tc->res[BK_VM]));
        }
        if (mode != RUN_VM) {
            velo_text_printf(stdout, ",\"native\":\"%s\"",
                             verdict_of(&tc->res[BK_NATIVE]));
        }
        velo_text_printf(stdout, ",\"ms\":%lld", r->ms);
        json_detail(tc, r, "");
        if (mode == RUN_BOTH) {
            if (diverged(tc)) {
                velo_text_puts(",\"diverged\":true", stdout);
            }
            if (diverged(tc) || tc->res[BK_NATIVE].declined) {
                json_detail(tc, &tc->res[BK_NATIVE], "native_");
            }
        }
        velo_text_puts("}\n", stdout);
    }
    tally_t c = tally(t, mode);
    velo_text_printf(stdout,
                     "{\"summary\":{\"tests\":%zu,\"failed\":%zu,"
                     "\"diverged\":%zu,\"declined\":%zu}}\n",
                     t->n, c.failed, c.diverged, c.declined);
}

/* @p r's failure as the human report's indented lines, after @p label. */
static void
human_detail(const test_case_t *tc, const test_result_t *r, const char *label)
{
    if (r->declined) {
        velo_text_printf(stdout, "  %s%s\n", label, text_of(r));
    } else if (!r->ran) {
        velo_text_printf(stdout, "  %sdid not finish: the run ended first\n",
                         label);
    } else if (r->is_error) {
        velo_text_printf(stdout, "  %sreturned the error %s\n", label,
                         text_of(r));
    } else if (r->failed) {
        velo_text_printf(stdout, "  %s%s:%ld: ", label, tc->path, r->line);
        for (const char *p = text_of(r); *p != '\0'; p++) {
            velo_text_putc(*p, stdout);
            if (*p == '\n') {
                velo_text_puts("  ", stdout);
            }
        }
        velo_text_putc('\n', stdout);
    } else {
        velo_text_printf(stdout, "  %sok\n", label);
    }
}

static void
report_human(const test_list_t *t, run_mode_t mode)
{
    for (size_t i = 0; i < t->n; i++) {
        const test_case_t *tc = &t->v[i];
        const test_result_t *r = primary(tc, mode);
        const test_result_t *nat = &tc->res[BK_NATIVE];
        if (mode == RUN_BOTH && diverged(tc)) {
            velo_text_printf(stdout, "%s.%s ... DIVERGED\n", tc->module,
                             tc->task);
            human_detail(tc, r, "vm: ");
            human_detail(tc, nat, "native: ");
            continue;
        }
        bool bad = result_bad(r);
        velo_text_printf(
            stdout, "%s.%s ... %s%s\n", tc->module, tc->task,
            r->declined ? "declined"
            : bad       ? "FAIL"
                        : "ok",
            mode == RUN_BOTH && nat->declined ? " (native: declined)" : "");
        if (bad || r->declined) {
            human_detail(tc, r, "");
        }
        if (mode == RUN_BOTH && nat->declined) {
            human_detail(tc, nat, "native: ");
        }
    }
    tally_t c = tally(t, mode);
    size_t passed =
        t->n - c.failed - c.diverged - (mode == RUN_NATIVE ? c.declined : 0);
    velo_text_printf(stdout, "%zu failed, %zu passed", c.failed, passed);
    if (mode == RUN_BOTH) {
        velo_text_printf(stdout, ", %zu diverged", c.diverged);
    }
    if (c.declined > 0) {
        velo_text_printf(stdout, ", %zu declined", c.declined);
    }
    velo_text_printf(stdout, " (%zu tests, %s, %lld ms virtual)\n", t->n,
                     mode == RUN_VM       ? "VM"
                     : mode == RUN_NATIVE ? "native"
                                          : "VM and native",
                     c.ms);
}

/* The first load's work, in its window: find the tests, and mark in
 * @p has_facts (NULL: not asked) each selected module that states a contract.
 */
typedef struct {
    const module_set_t *m;
    const char *only;
    test_list_t *tests;
    sbuf_t *imports;
    bool *has_facts;
} probe_ctx_t;

/* Does a task or method of module @p mod carry `@facts`? */
static bool
module_has_facts(const velo_ast_node_t *program, uint16_t mod)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d == NULL || d->mod_id != mod) {
            continue;
        }
        bool owner =
            d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_ENUM_DECL;
        size_t n = !owner ? 1 : d->b != NULL ? d->b->items.count : 0;
        for (size_t k = 0; k < n; k++) {
            const velo_ast_node_t *t = owner ? d->b->items.items[k] : d;
            for (size_t j = 0; t != NULL && t->kind == VELO_AST_TASK_DECL &&
                               j < t->metas.count;
                 j++) {
                const velo_ast_node_t *at = t->metas.items[j];
                if (at->text_len == 5 && memcmp(at->text, "facts", 5) == 0) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool
probe_inside(const velo_ast_node_t *program, const char *path, void *ctx)
{
    (void)path;
    probe_ctx_t *pc = ctx;
    for (size_t k = 0; pc->has_facts != NULL && k < pc->m->n; k++) {
        uint16_t mod = module_of(program, pc->m->names[k]);
        pc->has_facts[k] = mod != UINT16_MAX && module_has_facts(program, mod);
    }
    return find_tests(program, pc->m, pc->only, pc->tests, pc->imports);
}

/* Move @p src's cases to the end of @p dst; false when out of memory. */
static bool
test_list_append(test_list_t *dst, test_list_t *src)
{
    if (dst->cap - dst->n < src->n) {
        size_t cap = dst->n + src->n;
        test_case_t *grown = realloc(dst->v, cap * sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        dst->v = grown;
        dst->cap = cap;
    }
    for (size_t i = 0; i < src->n; i++) {
        dst->v[dst->n++] = src->v[i];
    }
    free(src->v);
    *src = (test_list_t){0};
    return true;
}

int
run_tests(const CliConfig *cli)
{
    module_set_t mods = {0};
    test_list_t tests = {0};
    sbuf_t probe = {0};
    sbuf_t imports = {0};
    sbuf_t runner = {0};
    test_list_t facts = {0};
    bool *has_facts = NULL;
    velo_lang_loaded_t loaded = {0};
    run_mode_t mode = cli->both ? RUN_BOTH : cli->native ? RUN_NATIVE : RUN_VM;
    mods.one_backend = mode != RUN_BOTH;
    int rc = 1;
    set_virtual_time_env();
    set_runner_log_env();
    set_runner_hash_env(cli);
    if (!select_modules(cli, &mods)) {
        goto done;
    }
    write_probe(&probe, &mods);
    /* Checked, so a test's own errors (its shape included) are reported
     * against it, never against the runner written from it. */
    if (probe.oom) {
        goto oom;
    }
    /* --list and --only pick tests: no contract is checked then. */
    bool contracts = !cli->list_tests && cli->only == NULL;
    has_facts = contracts ? calloc(mods.n + 1, sizeof *has_facts) : NULL;
    if (contracts && has_facts == NULL) {
        goto oom;
    }
    probe_ctx_t pc = {&mods, cli->only, &tests, &imports, has_facts};
    bool found =
        load_runner(mods.dir, &probe, true, probe_inside, &pc, &loaded);
    if (found) {
        velo_lang_loaded_free(&loaded);
    }
    if (imports.oom) {
        goto oom;
    }
    if (!found) {
        goto done;
    }
    /* Each selected module's contracts, as a build of it judges them; the
     * tests still run (DEC-TEST-43 (a)). */
    for (size_t k = 0; contracts && k < mods.n; k++) {
        if (has_facts[k] && !module_facts(&mods, k, &facts)) {
            goto done;
        }
    }
    if (cli->list_tests) {
        for (size_t i = 0; i < tests.n; i++) {
            velo_text_printf(stdout, "%s.%s\n", tests.v[i].module,
                             tests.v[i].task);
        }
        rc = 0;
        goto done;
    }
    if (mode != RUN_NATIVE) {
        write_runner(&runner, &mods, &tests, NULL, &imports, BK_VM);
        if (runner.oom) {
            goto oom;
        }
        if (!load_runner(mods.dir, &runner, false, NULL, NULL, &loaded)) {
            goto done;
        }
        bool ran = run_vm(&loaded, &tests);
        velo_lang_loaded_free(&loaded);
        if (!ran) {
            goto done;
        }
    }
    if (mode != RUN_VM) {
        bool build_failed = false;
        if (!run_native(&mods, &tests, &imports, &build_failed)) {
            goto done;
        }
        if (build_failed && mode == RUN_NATIVE) {
            goto done;
        }
        if (build_failed && !native_build_failed(&tests, &facts)) {
            goto oom;
        }
    }
    if (!test_list_append(&tests, &facts)) {
        goto oom;
    }
    if (cli->json) {
        report_json(&tests, mode);
    } else {
        report_human(&tests, mode);
    }
    tally_t c = tally(&tests, mode);
    rc = c.failed > 0 || c.diverged > 0 ? 1 : 0;
    goto done;
oom:
    velo_text_puts("velo: --test: out of memory\n", stderr);
done:
    free(probe.s);
    free(imports.s);
    free(runner.s);
    free(has_facts);
    test_list_free(&facts);
    test_list_free(&tests);
    module_set_free(&mods);
    return rc;
}
