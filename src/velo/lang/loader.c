/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file loader.c
 * @brief Multi-file loader for domain.velo (see loader.h).
 *
 * A depth-first walk of the import graph starting at the entry file: read +
 * lex + parse each file once (deduped by resolved path; a module is registered
 * BEFORE its imports are walked, so cycles terminate), then merge every loaded
 * module's task/struct declarations into one program. The merge is shallow —
 * the merged program's items point at nodes owned by the per-file ASTs — so the
 * loaded structure (and every file's source) must outlive both the merged AST
 * and any program compiled from it.
 */

#include "velo/lang/loader.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h" /* read_all, stat, readdir (module files, packages) */
#include "velo/lang/ast_imports.h" /* the merge checks' import scope */
#include "velo/lang/ast_module.h"  /* the module-path fold and helpers */
#include "velo/lang/checkstats.h"
#include "velo/lang/diag.h" /* velo_lang_diag_add_in (the load's diagnostics) */
#include "velo/lang/front_stack.h"
#include "velo/lang/lexer.h"
#include "velo/lang/loader_internal.h" /* shared load state */
#include "velo/lang/mangle.h"          /* velo_mangle_module_path */
#include "velo/lang/meta.h"            /* the module-level `@` attributes */
#include "velo/lang/parser.h"
#include "velo/lang/prelude_tokens.h" /* velo_lang_prelude_tokens_fill */
#include "velo/lang/stdlib.h" /* velo_lang_stdlib_source (embedded modules) */
#include "velo/session.h"     /* velo_session_getcwd: an absolute query entry */

void
loader_diag_set(velo_lang_eval_diag_t *diag, velo_error_code_t code,
                uint32_t line, uint32_t col, const char *msg)
{
    if (diag == NULL) {
        return;
    }
    diag->error = code;
    diag->line = line;
    diag->col = col;
    snprintf(diag->msg, sizeof(diag->msg), "%s", msg);
}

/* Report a load error IN a specific file — which is the whole point of the
 * loader's diagnostics, since a merged program spans several files and a bare
 * line:col would be read against the entry one.
 *
 * The two channels carry the file differently, deliberately:
 *
 *   - the diagnostic LIST holds it in the diagnostic's own `path` field, so the
 *     renderer prints it once, in the same shape as every other diagnostic;
 *   - `velo_lang_eval_diag_t` HAS a `path` field, but it is reserved for the
 *     RUNTIME fault position (T2b) and BORROWS `program->mod_paths`, which
 *     outlives the run. The loader must not set it: its own paths live in a
 *     `load_ctx_t` that is released before a failed load returns, so a caller
 *     would be handed a dangling pointer. A caller that passed no list learns
 *     the file from the message text instead — and there, and only there, the
 *     path is composed in.
 *
 * A caller that passes both reports from the list (the error is in it) and
 * never prints the composed copy, so the path is never doubled.
 *
 * NOT for an out-of-memory failure: recording into the list allocates, which is
 * exactly what has just failed. Those stay on the `diag` channel alone (via
 * loader_diag_set), where the caller's "an error the list does not carry"
 * fallback prints them. They have no file position anyway. */
/* The path a diagnostic names for a loaded file: NULL ("the file being
 * compiled") for an anonymous buffer's empty path. */
static const char *
diag_path(const char *path)
{
    return path != NULL && path[0] == '\0' ? NULL : path;
}

static void
load_fail(load_ctx_t *ctx, velo_lang_eval_diag_t *diag, velo_error_code_t code,
          const char *path, uint32_t line, uint32_t col, const char *msg)
{
    path = diag_path(path);
    /* A failed add (the list could not grow) needs no handling: it leaves the
     * list without the error, so the caller's "an error the list does not
     * carry" fallback prints the composed `diag` below — which still names the
     * file. */
    (void)velo_lang_diag_add_in(ctx->diags, path, VELO_LANG_SEVERITY_ERROR,
                                code, line, col, "%s", msg);
    if (diag == NULL) {
        return;
    }
    if (path == NULL) {
        loader_diag_set(diag, code, line, col, msg);
        return;
    }
    /* Length-bounded so the compose cannot overrun (loader_diag_set truncates
     * into diag->msg either way). */
    char composed[VELO_LANG_EVAL_ERROR_MAX + 256];
    snprintf(composed, sizeof(composed), "%.200s: %s", path, msg);
    loader_diag_set(diag, code, line, col, composed);
}

/* @p name (a canonical module path, @p n bytes) as a path under @p root:
 * `gpu.cuda` -> "<root>gpu/cuda" + @p suffix (owned; '.' becomes '/', which
 * Windows accepts beside a '\\'-rooted entry). NULL on OOM. */
static char *
path_in(const char *root, const char *name, size_t n, const char *suffix)
{
    size_t rlen = strlen(root);
    size_t slen = strlen(suffix);
    char *out = malloc(rlen + n + slen + 1);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, root, rlen + 1); /* its NUL is overwritten below */
    for (size_t i = 0; i < n; i++) {
        char ch = name[i];
        if (ch == '.') {
            ch = '/';
        }
        out[rlen + i] = ch;
    }
    memcpy(out + rlen + n, suffix, slen + 1);
    return out;
}

/* Notes that @p path (taken over) was probed as a directory (@p dir) or a
 * file and found nothing. On OOM the set is marked lost. */
static void
absent_note(const load_ctx_t *ctx, char *path, bool dir)
{
    absent_set_t *a = ctx->absent;
    if (path == NULL) {
        a->lost = true;
        return;
    }
    for (size_t i = 0; i < a->count; i++) {
        if (a->dirs[i] == dir && strcmp(a->paths[i], path) == 0) {
            free(path);
            return;
        }
    }
    if (a->count == a->cap) {
        size_t cap = a->cap == 0 ? 8 : a->cap * 2;
        char **paths = (char **)realloc((void *)a->paths, cap * sizeof *paths);
        if (paths != NULL) {
            a->paths = paths;
        }
        bool *dirs = realloc(a->dirs, cap * sizeof *dirs);
        if (dirs != NULL) {
            a->dirs = dirs;
        }
        if (paths == NULL || dirs == NULL) {
            free(path);
            a->lost = true;
            return;
        }
        a->cap = cap;
    }
    a->paths[a->count] = path;
    a->dirs[a->count] = dir;
    a->count++;
}

/* Does @p root hold module path @p name as a file or a package directory? */
static bool
root_holds(const load_ctx_t *ctx, const char *root, const char *name, size_t n)
{
    char *file = path_in(root, name, n, ".velo");
    char *dir = path_in(root, name, n, "");
    velo_file_info_t fi = {0};
    velo_file_info_t di = {0};
    if (file != NULL) {
        (void)velo_file_stat(file, &fi);
    }
    if (dir != NULL) {
        (void)velo_file_stat(dir, &di);
    }
    if (fi.exists || di.is_dir) {
        free(file);
        free(dir);
        return true;
    }
    absent_note(ctx, file, false);
    absent_note(ctx, dir, true);
    return false;
}

/* The search root that holds @p name: the entry's directory, else the extra
 * root when one is set and holds it (else the entry's, so a miss names the
 * first place looked). */
static const char *
pick_root(const load_ctx_t *ctx, const char *name, size_t n)
{
    if (ctx->extra_root != NULL && !root_holds(ctx, ctx->root, name, n) &&
        root_holds(ctx, ctx->extra_root, name, n)) {
        return ctx->extra_root;
    }
    return ctx->root;
}

/* @p name as a path under the search root that holds it (pick_root). */
static char *
path_under_root(const load_ctx_t *ctx, const char *name, size_t n,
                const char *suffix)
{
    return path_in(pick_root(ctx, name, n), name, n, suffix);
}

/* What a module path names under the search root. */
typedef enum {
    PATH_MISSING, /* neither a module file nor a package directory */
    PATH_MODULE,  /* <root>/p.velo */
    PATH_PACKAGE, /* <root>/p/ */
    PATH_BOTH,    /* both: a load error (DEC-PKG-3) */
    PATH_OOM
} path_kind_t;

static path_kind_t
path_kind(const load_ctx_t *ctx, const char *name, size_t n)
{
    const char *root = pick_root(ctx, name, n);
    char *file = path_in(root, name, n, ".velo");
    char *dir = path_in(root, name, n, "");
    if (file == NULL || dir == NULL) {
        free(file);
        free(dir);
        return PATH_OOM;
    }
    velo_file_info_t fi = {0};
    velo_file_info_t di = {0};
    (void)velo_file_stat(file, &fi);
    (void)velo_file_stat(dir, &di);
    /* The sibling of a found path is the one that makes it ambiguous
     * (DEC-PKG-3); a package's missing .velo is the case that matters. */
    if (fi.exists) {
        free(file);
    } else {
        absent_note(ctx, file, false);
    }
    if (di.is_dir) {
        free(dir);
    } else {
        absent_note(ctx, dir, true);
    }
    if (fi.exists && di.is_dir) {
        return PATH_BOTH;
    }
    return di.is_dir ? PATH_PACKAGE : fi.exists ? PATH_MODULE : PATH_MISSING;
}

/* The head segment of a module path is a STANDARD package (`gpu` of
 * `gpu.mykernel`)? Then the whole path is the stdlib's to answer: a standard
 * package reserves its first segment, as a standard module reserves its name
 * (DEC-PKG-4), so no file under the root is looked at. */
static bool
head_is_stdlib_package(const char *name, size_t n)
{
    const char *dot = memchr(name, '.', n);
    size_t head = dot != NULL ? (size_t)(dot - name) : n;
    return velo_lang_stdlib_is_package(name, head);
}

/* What module path @p name names, the stdlib first: a standard module, a
 * standard package, nothing under a reserved standard head, else whatever
 * the root holds (path_kind). */
static path_kind_t
module_kind(const load_ctx_t *ctx, const char *name, size_t n)
{
    if (velo_lang_stdlib_source(name, n) != NULL) {
        return PATH_MODULE;
    }
    if (velo_lang_stdlib_is_package(name, n)) {
        return PATH_PACKAGE;
    }
    if (head_is_stdlib_package(name, n)) {
        return PATH_MISSING;
    }
    return path_kind(ctx, name, n);
}

/* The synthetic path "<name>" of standard module @p name (owned; NULL on
 * OOM). */
static char *
stdlib_path(const char *name, size_t n)
{
    char *out = malloc(n + 3); /* '<' + name + '>' + NUL */
    if (out == NULL) {
        return NULL;
    }
    out[0] = '<';
    memcpy(out + 1, name, n);
    out[n + 1] = '>';
    out[n + 2] = '\0';
    return out;
}

/* Resolve canonical module path @p name (length @p n) to the path it loads
 * under (owned). NULL on OOM.
 *
 * A STANDARD-LIBRARY module has no file: its source is embedded in the binary
 * (stdlib.h), so it resolves to the synthetic path "<name>". That cannot
 * collide with an imported module's path — not because '<' is illegal in a
 * filename (on POSIX it is not), but because a user module's path always ends
 * in ".velo", so it can never END in '>'. The synthetic path is still just a
 * string: it dedups through loader_find_loaded and reads correctly in a load
 * diagnostic ("<math>:12: …") like any other path.
 *
 * The standard library is consulted FIRST, so its module names are reserved: a
 * math.velo sitting beside the importing file does not shadow the standard
 * `math`. Python resolves the other way and it is a well-known trap; here `from
 * math import sin` means the same thing in every program.
 *
 * Every other module resolves ABSOLUTELY, under the entry file's directory
 * (`gpu.cuda` is "<root>gpu/cuda.velo"), whoever imports it: one file has one
 * module path (docs/packages-design.md DEC-PKG-2). */
static char *
resolve_module(const load_ctx_t *ctx, const char *name, size_t n)
{
    if (velo_lang_stdlib_source(name, n) != NULL) {
        return stdlib_path(name, n);
    }
    return path_under_root(ctx, name, n, ".velo");
}

/* The embedded source for a synthetic standard-library path ("<math>"), or NULL
 * for an ordinary file path. The round-trip through the path string keeps the
 * path the single module identity: everything downstream of resolution —
 * dedup, diagnostics, the file record — treats a standard module like any
 * other. */
const char *
loader_stdlib_source_for_path(const char *path)
{
    size_t n = strlen(path);
    if (n < 3 || path[0] != '<' || path[n - 1] != '>') {
        return NULL;
    }
    return velo_lang_stdlib_source(path + 1, n - 2);
}

/* True when `from nullable import ...` names the retired standard module: no
 * embedded source and no `nullable.velo` beside the importer at @p child. A
 * user's own nullable.velo still loads. */
static bool
import_is_retired_nullable(const velo_ast_node_t *imp, const char *child)
{
    if (imp->text_len != 8 || memcmp(imp->text, "nullable", 8) != 0 ||
        child[0] == '<') {
        return false;
    }
    FILE *fp = fopen(child, "rb");
    if (fp != NULL) {
        (void)fclose(fp);
        return false;
    }
    return true;
}

/* Index of an already-loaded file by path, or -1. */
int
loader_find_loaded(const load_ctx_t *ctx, const char *path)
{
    for (size_t i = 0; i < ctx->count; i++) {
        if (strcmp(ctx->files[i].path, path) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* True if @p ast declares a task or struct named @p name (length @p n). */
bool
loader_module_declares(const velo_ast_node_t *ast, const char *name, size_t n)
{
    for (size_t i = 0; i < ast->items.count; i++) {
        const velo_ast_node_t *d = ast->items.items[i];
        if ((d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_PROTOCOL_DECL ||
             d->kind == VELO_AST_ENUM_DECL || d->kind == VELO_AST_SUM_DECL ||
             d->kind == VELO_AST_REFINE_DECL ||
             d->kind == VELO_AST_CONST_DECL) &&
            d->text_len == n && memcmp(d->text, name, n) == 0) {
            return true;
        }
    }
    return false;
}

/* The written module path @p text / @p len with its whitespace dropped
 * (`gpu . cuda` is `gpu.cuda`): the canonical spelling (owned). NULL on OOM. */
static char *
canonical_module_path(const char *text, uint32_t len, size_t *out_len)
{
    /* Zeroed: the dropped whitespace leaves a NUL-padded tail. */
    char *out = calloc((size_t)len + 1, 1);
    if (out == NULL) {
        return NULL;
    }
    size_t k = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (!velo_ast_module_path_space(text[i])) {
            out[k++] = text[i];
        }
    }
    out[k] = '\0';
    *out_len = k;
    return out;
}

static int
cmp_cstr(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* "'gpu' is a package; import one of its modules: gpu.cuda, gpu.metal" into
 * @p msg: the modules are the package directory's `.velo` files (DEC-PKG-5).
 * The listing is best effort: an unreadable directory (or one a --file-root
 * sandbox hides) lists nothing. */
static void
package_import_message(const load_ctx_t *ctx, const char *name, size_t nlen,
                       char *msg, size_t cap)
{
    int at = snprintf(msg, cap,
                      "'%s' is a package, not a module; import one of its "
                      "modules (import %s.<module>)",
                      name, name);
    if (velo_lang_stdlib_is_package(name, nlen)) {
        /* A standard package's modules: the embedded table, in its order
         * (sorted by the embed). */
        const char *m = NULL;
        bool first = true;
        for (size_t i = 0; (m = velo_lang_stdlib_name(i)) != NULL && at > 0 &&
                           (size_t)at < cap;
             i++) {
            if (strlen(m) > nlen && memcmp(m, name, nlen) == 0 &&
                m[nlen] == '.') {
                at += snprintf(msg + at, cap - (size_t)at, "%s%s",
                               first ? ": " : ", ", m);
                first = false;
            }
        }
        return;
    }
    char *dir = path_under_root(ctx, name, nlen, "");
    velo_dir_listing_t ls = {0};
    if (dir == NULL || velo_file_readdir_rooted(dir, &ls) != VELO_SUCCESS) {
        free(dir);
        return;
    }
    free(dir);
    const char **mods =
        ls.count > 0 ? (const char **)calloc(ls.count, sizeof(char *)) : NULL;
    size_t nmods = 0;
    for (size_t i = 0; mods != NULL && i < ls.count; i++) {
        size_t n = strlen(ls.entries[i].name);
        if (!ls.entries[i].is_dir && n > 5 &&
            strcmp(ls.entries[i].name + n - 5, ".velo") == 0) {
            mods[nmods++] = ls.entries[i].name;
        }
    }
    if (nmods > 1) {
        qsort((void *)mods, nmods, sizeof(char *), cmp_cstr);
    }
    for (size_t i = 0; i < nmods && at > 0 && (size_t)at < cap; i++) {
        at += snprintf(msg + at, cap - (size_t)at, "%s%s.%.*s",
                       i == 0 ? ": " : ", ", name, (int)(strlen(mods[i]) - 5),
                       mods[i]);
    }
    free((void *)mods);
    velo_file_dir_listing_free(&ls);
}

/* Refuse a module path one of whose prefixes (or itself) is both a module
 * file and a package directory, `gpu.velo` beside `gpu/` (DEC-PKG-3): which
 * one `gpu.cuda` meant would be a guess. A stdlib module name is not looked
 * up on disk. */
static velo_error_code_t
check_path_unambiguous(load_ctx_t *ctx, size_t self, const velo_ast_node_t *at,
                       const char *name, size_t n, velo_lang_eval_diag_t *diag)
{
    for (size_t k = 1; k <= n; k++) {
        if (k < n && name[k] != '.') {
            continue;
        }
        if (velo_lang_stdlib_source(name, k) != NULL ||
            head_is_stdlib_package(name, k)) {
            continue;
        }
        path_kind_t kind = path_kind(ctx, name, k);
        if (kind == PATH_OOM) {
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        if (kind == PATH_BOTH) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "'%.*s' is both a module (%.*s.velo) and a package "
                     "directory (%.*s/); rename one of them",
                     (int)k, name, (int)k, name, (int)k, name);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path,
                      at->line, at->col, msg);
            return VELO_ERROR_LANG_NAME;
        }
    }
    return VELO_SUCCESS;
}

/* Insert @p node at index @p at of @p list. False on OOM. */
static bool
list_insert(velo_ast_list_t *list, size_t at, velo_ast_node_t *node)
{
    if (list->count == list->cap) {
        size_t cap = list->cap == 0 ? 4 : list->cap * 2;
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)list->items, cap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        list->items = grown;
        list->cap = cap;
    }
    memmove((void *)&list->items[at + 1], (void *)&list->items[at],
            (list->count - at) * sizeof(*list->items));
    list->items[at] = node;
    list->count++;
    return true;
}

/* Keep @p str (owned) alive as long as the load; NULL on OOM (freed). */
static const char *
ctx_keep(load_ctx_t *ctx, char *str)
{
    char **grown =
        (char **)realloc((void *)ctx->strs, (ctx->nstrs + 1) * sizeof(char *));
    if (grown == NULL) {
        free(str);
        return NULL;
    }
    ctx->strs = grown;
    ctx->strs[ctx->nstrs++] = str;
    return str;
}

/* `from gpu import cuda, metal as m`, where `gpu` is a PACKAGE: a package
 * declares nothing, so each item names a module, and the node becomes one
 * `import gpu.<item> as <local>` per item (docs/packages-design.md section
 * 2), at index @p i and after it. */
static velo_error_code_t
rewrite_from_package(load_ctx_t *ctx, size_t self, velo_ast_node_t *ast,
                     size_t i, const char *pkg, size_t plen,
                     velo_lang_eval_diag_t *diag)
{
    velo_ast_node_t *imp = ast->items.items[i];
    const char *path = ctx->files[self].path;
    if (imp->items.count == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "'%s' is a package: import its modules by name (from %s "
                 "import <module>), not '*'",
                 pkg, pkg);
        load_fail(ctx, diag, VELO_ERROR_LANG_NAME, path, imp->line, imp->col,
                  msg);
        return VELO_ERROR_LANG_NAME;
    }
    /* Item k's module path (kept by ctx for the rewritten node's text). */
    const char **mods =
        (const char **)calloc(imp->items.count, sizeof(const char *));
    if (mods == NULL) {
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    for (size_t k = 0; k < imp->items.count; k++) {
        const velo_ast_node_t *it = imp->items.items[k];
        size_t mlen = plen + 1 + it->text_len + 1;
        char *mod = malloc(mlen);
        if (mod == NULL || ctx_keep(ctx, mod) == NULL) {
            free((void *)mods);
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        mods[k] = mod;
        snprintf(mod, mlen, "%s.%.*s", pkg, (int)it->text_len, it->text);
        path_kind_t kind = module_kind(ctx, mod, mlen - 1);
        if (kind == PATH_OOM) {
            free((void *)mods);
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        if (kind == PATH_MISSING) {
            free((void *)mods);
            char msg[256];
            snprintf(msg, sizeof(msg),
                     velo_lang_stdlib_is_package(pkg, plen)
                         ? "standard package '%s' has no module '%.*s' (a "
                           "standard package's name is reserved, as a "
                           "standard module's is)"
                         : "package '%s' has no module '%.*s'",
                     pkg, (int)it->text_len, it->text);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME, path, it->line, it->col,
                      msg);
            return VELO_ERROR_LANG_NAME;
        }
    }
    /* Every item names a module: rewrite. Item k's node becomes the alias
     * IDENT (its `as` name when it has one). */
    velo_ast_list_t items = imp->items;
    imp->items = (velo_ast_list_t){0};
    velo_error_code_t rc = VELO_SUCCESS;
    for (size_t k = 0; k < items.count; k++) {
        velo_ast_node_t *it = items.items[k];
        if (rc != VELO_SUCCESS) {
            velo_ast_free(it);
            continue;
        }
        velo_ast_node_t *node = k == 0 ? imp : calloc(1, sizeof(*node));
        if (node == NULL || (k > 0 && !list_insert(&ast->items, i + k, node))) {
            free(k == 0 ? NULL : node);
            velo_ast_free(it);
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            rc = VELO_ERROR_OUT_OF_MEMORY;
            continue;
        }
        velo_ast_node_t *alias = it;
        if (it->a != NULL) {
            alias = it->a;
            it->a = NULL;
            velo_ast_free(it);
        }
        node->kind = VELO_AST_IMPORT;
        node->line = alias->line;
        node->col = alias->col;
        node->aux = -1;
        node->flag = true;
        node->a = alias;
        node->text = mods[k];
        node->text_len = (uint32_t)strlen(mods[k]);
    }
    free((void *)items.items);
    free((void *)mods);
    return rc;
}

/* A standard module that MOVED: an import of its old name resolves to the
 * new one and warns, until the release that removes the row (the
 * release-checklist row names it). A shim module could not stand in: an
 * import validates names against the file's own declarations, and there is
 * no re-export (docs/packages-design.md section 7). */
static const velo_lang_module_rename_t k_module_renames[] = {
    {"cuda", "gpu.cuda", "0.2.0"},
    {"velo", "velo.core", "0.2.0"},
};

const velo_lang_module_rename_t *
velo_lang_module_rename_find(const char *name, size_t len)
{
    for (size_t k = 0; k < sizeof k_module_renames / sizeof *k_module_renames;
         k++) {
        if (strlen(k_module_renames[k].old_name) == len &&
            memcmp(k_module_renames[k].old_name, name, len) == 0) {
            return &k_module_renames[k];
        }
    }
    return NULL;
}

/* A module's old name may now be a standard PACKAGE as well (`velo`, whose
 * module moved to `velo.core`): `from velo import core` imports that
 * package's modules, not the old module's members, so the rename leaves it
 * alone. True when the from-import @p imp names only modules of the package
 * @p name. */
static bool
from_imports_package_modules(const velo_ast_node_t *imp, const char *name,
                             size_t len)
{
    if (imp->flag || imp->items.count == 0 ||
        !velo_lang_stdlib_is_package(name, len)) {
        return false;
    }
    for (size_t k = 0; k < imp->items.count; k++) {
        const velo_ast_node_t *it = imp->items.items[k];
        char mod[256];
        int n = snprintf(mod, sizeof mod, "%.*s.%.*s", (int)len, name,
                         (int)it->text_len, it->text);
        if (n < 0 || (size_t)n >= sizeof mod ||
            velo_lang_stdlib_source(mod, (size_t)n) == NULL) {
            return false;
        }
    }
    return true;
}

/* When @p *name is a renamed module's old name: warn, switch @p *name to the
 * new path, and keep what the import BINDS as written: `import cuda` gets
 * the alias `cuda` (the canonical name would otherwise move its qualifier to
 * `gpu.cuda`), so old code compiles unchanged. */
static velo_error_code_t
apply_module_rename(load_ctx_t *ctx, size_t self, velo_ast_node_t *imp,
                    char **name, size_t *nlen, velo_lang_eval_diag_t *diag)
{
    const velo_lang_module_rename_t *rn =
        velo_lang_module_rename_find(*name, *nlen);
    if (rn == NULL || from_imports_package_modules(imp, *name, *nlen)) {
        return VELO_SUCCESS;
    }
    size_t new_len = strlen(rn->new_name);
    char *moved = malloc(new_len + 1);
    velo_ast_node_t *alias =
        imp->flag && imp->a == NULL ? calloc(1, sizeof(*alias)) : NULL;
    if (moved == NULL || (imp->flag && imp->a == NULL && alias == NULL) ||
        !velo_lang_meta_warn_module_renamed(
            imp->text, imp->text_len, rn->new_name, rn->removed_in, !imp->flag,
            diag_path(ctx->files[self].path), imp->line, imp->col,
            ctx->diags)) {
        free(moved);
        free(alias);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (alias != NULL) {
        alias->kind = VELO_AST_IDENT;
        alias->aux = -1;
        /* At the import statement: the written name's own column is not on
         * the node. */
        alias->line = imp->line;
        alias->col = imp->col;
        alias->text = imp->text; /* the written name, in the source */
        alias->text_len = imp->text_len;
        imp->a = alias;
    }
    memcpy(moved, rn->new_name, new_len + 1);
    free(*name);
    *name = moved;
    *nlen = new_len;
    return VELO_SUCCESS;
}

/* Resolve the module path of the import at @p ast items[@p i] to its
 * canonical spelling (@p *want, owned), refusing what is not a module: a
 * path that is both a module and a package, and `import <package>`. A
 * `from <package> import …` is rewritten in place first. */
static velo_error_code_t
import_module_path(load_ctx_t *ctx, size_t self, velo_ast_node_t *ast, size_t i,
                   char **want, size_t *want_len, velo_lang_eval_diag_t *diag)
{
    velo_ast_node_t *imp = ast->items.items[i];
    size_t nlen = 0;
    char *name = canonical_module_path(imp->text, imp->text_len, &nlen);
    if (name == NULL) {
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (!imp->derived) {
        velo_error_code_t rc =
            apply_module_rename(ctx, self, imp, &name, &nlen, diag);
        if (rc != VELO_SUCCESS) {
            free(name);
            return rc;
        }
    }
    if (imp->derived || velo_lang_stdlib_source(name, nlen) != NULL) {
        *want = name;
        *want_len = nlen;
        return VELO_SUCCESS;
    }
    velo_error_code_t rc =
        check_path_unambiguous(ctx, self, imp, name, nlen, diag);
    path_kind_t kind = PATH_MISSING;
    if (rc == VELO_SUCCESS) {
        kind = module_kind(ctx, name, nlen);
        if (kind == PATH_OOM) {
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            rc = VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    if (rc == VELO_SUCCESS && kind == PATH_MISSING &&
        head_is_stdlib_package(name, nlen)) {
        const char *dot = memchr(name, '.', nlen);
        size_t head = dot != NULL ? (size_t)(dot - name) : nlen;
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "standard package '%.*s' has no module '%s' (a standard "
                 "package's name is reserved, as a standard module's is)",
                 (int)head, name, dot != NULL ? dot + 1 : "");
        load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path,
                  imp->line, imp->col, msg);
        rc = VELO_ERROR_LANG_NAME;
    }
    if (rc == VELO_SUCCESS && kind == PATH_PACKAGE && imp->flag) {
        char msg[512];
        package_import_message(ctx, name, nlen, msg, sizeof(msg));
        load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path,
                  imp->line, imp->col, msg);
        rc = VELO_ERROR_LANG_NAME;
    }
    if (rc == VELO_SUCCESS && kind == PATH_PACKAGE) {
        rc = rewrite_from_package(ctx, self, ast, i, name, nlen, diag);
        free(name);
        /* Node i is now `import <package>.<module> as <local>`. */
        return rc != VELO_SUCCESS ? rc
                                  : import_module_path(ctx, self, ast, i, want,
                                                       want_len, diag);
    }
    if (rc != VELO_SUCCESS) {
        free(name);
        return rc;
    }
    *want = name;
    *want_len = nlen;
    return VELO_SUCCESS;
}

/* Remove every `@test` task from module @p ast: after the parse (a syntax
 * error in a test is still reported) and before anything checks it, so a
 * test reaches no build but `velo --test`. */
static void
drop_tests(velo_ast_node_t *ast)
{
    size_t kept = 0;
    for (size_t i = 0; i < ast->items.count; i++) {
        velo_ast_node_t *d = ast->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && velo_lang_meta_is_test(d)) {
            velo_ast_free(d);
            continue;
        }
        ast->items.items[kept++] = d;
    }
    ast->items.count = kept;
}

/* Lex module @p path into @p toks: a standard-library module from its
 * embedded source (the prelude from its pre-lexed table, prelude_tokens.h,
 * unless the table is stale), the entry from the caller's text when given,
 * anything else from the file. @p path stays the caller's. */
velo_error_code_t
loader_read_module_tokens(load_ctx_t *ctx, const char *path,
                          velo_token_list_t *toks, velo_lang_eval_diag_t *diag)
{
    char *src = NULL;
    size_t len = 0;
    velo_error_code_t rc;
    const bool supplied = ctx->count == 0 && ctx->entry_src != NULL;
    const char *embedded =
        supplied ? ctx->entry_src : loader_stdlib_source_for_path(path);
    if (embedded != NULL) {
        len = supplied ? ctx->entry_len : strlen(embedded);
        src = malloc(len + 1);
        if (src == NULL) {
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        memcpy(src, embedded, len);
        src[len] = '\0';
        rc = VELO_SUCCESS;
    } else {
        rc = velo_file_read_all(path, &src, &len);
    }
    if (rc != VELO_SUCCESS) {
        load_fail(ctx, diag, rc, path, 0, 0, "cannot read module");
        return rc;
    }
    if (embedded == NULL || strcmp(path, PRELUDE_PATH) != 0 ||
        !velo_lang_prelude_tokens_fill(src, len, toks)) {
        velo_lexer_run(src, len, toks);
    }
    free(src); /* toks holds its own copy */
    return VELO_SUCCESS;
}

/* A '.', '/' or '\\': where a module path or a root-relative file path
 * breaks between package segments. */
static bool
is_segment_break(char ch)
{
    return ch == '.' || ch == '/' || ch == '\\';
}

/* True when a segment of module path @p name starts with '_': the module
 * (`vpk._impl`) or a package holding it (`vpk._impl.x`) is internal. *@p
 * pkg_len is then the length of the package holding the LAST such segment
 * (0 when it is the first), the narrowest whose subtree may import it. */
static bool
module_internal_package(const char *name, size_t n, size_t *pkg_len)
{
    bool found = false;
    for (size_t start = 0; start < n;) {
        size_t end = start;
        while (end < n && name[end] != '.') {
            end++;
        }
        if (velo_ast_name_is_private(name + start, (uint32_t)(end - start))) {
            found = true;
            *pkg_len = start > 0 ? start - 1 : 0;
        }
        start = end + 1;
    }
    return found;
}

/* Module @p mod (a dotted name, or a root-relative file path without its
 * ".velo") lies in the subtree of package @p pkg; every module of a root is
 * under the top level (@p plen 0). */
static bool
module_under_package(const char *mod, size_t mlen, const char *pkg, size_t plen)
{
    if (plen == 0) {
        return true;
    }
    if (mlen <= plen || !is_segment_break(mod[plen])) {
        return false;
    }
    for (size_t i = 0; i < plen; i++) {
        char a = mod[i];
        if (is_segment_break(a) && pkg[i] == '.') {
            continue;
        }
        if (a != pkg[i]) {
            return false;
        }
    }
    return true;
}

static bool
path_is_absolute(const char *p)
{
    return p[0] == '/' || p[0] == '\\' || (p[0] != '\0' && p[1] == ':');
}

/* Does extra root @p root prefix @p path (*@p found)? Then *@p out is the
 * prefix's length. The empty root is the working directory: it prefixes a
 * relative path as written and an absolute one as the cwd's own path. False on
 * OOM. */
static bool
extra_root_prefix(const char *root, const char *path, bool *found, size_t *out)
{
    size_t rlen = strlen(root);
    *found = false;
    *out = 0;
    if (rlen > 0 || !path_is_absolute(path)) {
        *found = strncmp(path, root, rlen) == 0;
        *out = *found ? rlen : 0;
        return true;
    }
    char *cwd = velo_session_getcwd(NULL);
    if (cwd == NULL) {
        return false;
    }
    size_t clen = strlen(cwd);
    bool sep = clen > 0 && (cwd[clen - 1] == '/' || cwd[clen - 1] == '\\');
    if (strncmp(path, cwd, clen) == 0 &&
        (sep || path[clen] == '/' || path[clen] == '\\')) {
        *found = true;
        *out = sep ? clen : clen + 1;
    }
    free(cwd);
    return true;
}

/* The module path of file @p self as its imports name their importer (@p
 * *name, @p *len bytes; a '/' or '\\' may stand for a '.'): @p loading, the
 * name its importer is loading it under, else a standard module's own name,
 * else its path under the extra root or the entry's root without ".velo"
 * (the entry is a module of that root). False on OOM. */
static bool
importer_module_path(const load_ctx_t *ctx, size_t self, const char *loading,
                     const char **name, size_t *len)
{
    if (loading != NULL) {
        *name = loading;
        *len = strlen(loading);
        return true;
    }
    const char *path = ctx->files[self].path;
    size_t n = strlen(path);
    if (n >= 2 && path[0] == '<' && path[n - 1] == '>') {
        *name = path + 1;
        *len = n - 2;
        return true;
    }
    size_t rlen = 0;
    bool found = false;
    if (ctx->extra_root != NULL &&
        !extra_root_prefix(ctx->extra_root, path, &found, &rlen)) {
        return false;
    }
    if (!found && strncmp(path, ctx->root, strlen(ctx->root)) == 0) {
        rlen = strlen(ctx->root);
    }
    n -= rlen;
    if (n > 5 && strcmp(path + rlen + n - 5, ".velo") == 0) {
        n -= 5;
    }
    *name = path + rlen;
    *len = n;
    return true;
}

/* A test reaches what is private to the module at @p of_path: the `velo
 * --test` runner reaches every module, a module's own `_test` module (kept by
 * the runner or a query) reaches it. */
static bool
test_reaches_private(const load_ctx_t *ctx, size_t self, const char *of_path)
{
    return (ctx->tests && self == 0) ||
           ((ctx->tests || ctx->keep_tests) &&
            velo_ast_path_is_test_of(ctx->files[self].path, of_path));
}

/* A package-internal module (`pkg._mod` or `pkg._sub.mod`, resolved to @p
 * child) is imported only from its package's subtree in the same root (a
 * standard one by the standard library, a user one by the user's modules), or
 * by a test as a test reaches a `_name` (test_reaches_private). */
static velo_error_code_t
check_internal_module(load_ctx_t *ctx, size_t self, const char *self_name,
                      const velo_ast_node_t *imp, const char *want,
                      size_t want_len, const char *child,
                      velo_lang_eval_diag_t *diag)
{
    size_t plen = 0;
    if (imp->derived || !module_internal_package(want, want_len, &plen) ||
        test_reaches_private(ctx, self, child)) {
        return VELO_SUCCESS;
    }
    const char *iname = NULL;
    size_t ilen = 0;
    if (!importer_module_path(ctx, self, self_name, &iname, &ilen)) {
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    bool std_child = child[0] == '<';
    bool std_self = ctx->files[self].path[0] == '<';
    if (std_child == std_self &&
        module_under_package(iname, ilen, want, plen)) {
        return VELO_SUCCESS;
    }
    char msg[320];
    if (plen == 0) {
        snprintf(msg, sizeof(msg),
                 "module '%.*s' is internal to %s (a leading '_' on a module "
                 "or package)",
                 (int)want_len, want,
                 std_child ? "the standard library" : "the program's modules");
    } else {
        snprintf(msg, sizeof(msg),
                 "module '%.*s' is internal to package '%.*s' (a leading "
                 "'_' on a module or package: only modules under '%.*s' "
                 "import it)",
                 (int)want_len, want, (int)plen, want, (int)plen, want);
    }
    load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path, imp->line,
              imp->col, msg);
    return VELO_ERROR_LANG_NAME;
}

/* Load the file at @p path (taking ownership of it) and, depth-first, every
 * module it imports. Registers before recursing so cycles terminate. Returns
 * VELO_SUCCESS or a failure code (diag filled). @p path is freed here. */
velo_error_code_t
loader_load_one(load_ctx_t *ctx, char *path, velo_lang_eval_diag_t *diag)
{
    /* Borrowed: the importer's `want`, which outlives this call (freed or
     * kept as the file's name only after it returns). */
    const char *self_name = ctx->pending_name;
    ctx->pending_name = NULL;
    if (loader_find_loaded(ctx, path) >= 0) {
        free(path); /* already loaded — dedup */
        return VELO_SUCCESS;
    }

    loaded_file_t f = {0};
    if (ctx->prelude_toks != NULL && strcmp(path, PRELUDE_PATH) == 0) {
        f.toks =
            *ctx->prelude_toks; /* loader_load_prelude's choice, taken over */
        ctx->prelude_toks = NULL;
    } else {
        velo_error_code_t rc =
            loader_read_module_tokens(ctx, path, &f.toks, diag);
        if (rc != VELO_SUCCESS) {
            free(path);
            return rc;
        }
    }
    f.path = path; /* take ownership */
    velo_parse_diag_t pdiag = {0};
    velo_error_code_t rc = velo_parse(&f.toks, &f.ast, &pdiag);
    if (rc != VELO_SUCCESS) {
        load_fail(ctx, diag, pdiag.error, path, pdiag.error_line,
                  pdiag.error_col, pdiag.error_msg);
        velo_token_list_destroy(&f.toks);
        free(path);
        return rc;
    }
    if (f.ast->doc == NULL) {
        load_fail(ctx, diag, VELO_ERROR_LANG_TYPE, path, 1, 1,
                  "a module requires a docstring (a string literal at the top "
                  "of the file)");
        velo_ast_free(f.ast);
        velo_token_list_destroy(&f.toks);
        free(path);
        return VELO_ERROR_LANG_TYPE;
    }
    /* This module's OWN attributes (those above its docstring). The merged
     * program carries only the main module's, so an imported module's are
     * checked here, per file, as it is read — otherwise a bogus `@attribute` in
     * an imported module would never be seen. The ENTRY module is checked here
     * too and again by the meta layer's own pass; harmless (the check is pure).
     */
    velo_lang_eval_diag_t mdiag = {0};
    rc = velo_lang_meta_check_module(f.ast, &mdiag);
    /* `@abi` IS THE MODULE GRAPH'S BUSINESS, so its placement is refused here
     * — the one pass that can tell an imported module from the entry one.
     * merge_program borrows the MAIN module's `metas` and nothing else, so an
     * `@abi` written in an imported module reaches no backend and changes no
     * symbol: it would be a file asking for a prefix and getting the default,
     * with nothing anywhere to say why. `ctx->count == 0` is the entry module
     * (files are appended below, after this check), the same indexing
     * merge_program's `files[0]` relies on. */
    if (rc == VELO_SUCCESS && ctx->count > 0 &&
        velo_lang_meta_abi_prefix(f.ast, NULL) != NULL) {
        load_fail(ctx, diag, VELO_ERROR_LANG_TYPE, path, 1, 1,
                  "'@abi' sets the C symbol prefix of the whole compiled UNIT, "
                  "so it belongs in the module being compiled — an imported "
                  "module's copy would be silently ignored");
        velo_ast_free(f.ast);
        velo_token_list_destroy(&f.toks);
        free(path);
        return VELO_ERROR_LANG_TYPE;
    }
    if (rc == VELO_SUCCESS) {
        /* …and this module's compile-time ACTIONS (`@compile_error("…")` and
         * its siblings) fire HERE — as the file is READ, which is what an
         * action means, and before its own imports are even walked. Here is
         * also the ONLY place they can fire: the merge keeps each module's
         * declarations, not the modules, so a META node never reaches the
         * merged program.
         *
         * `path` rides along so a warning or note from an imported module is
         * attributed to THAT file, not to the entry one. */
        rc = velo_lang_meta_actions(f.ast, diag_path(path), ctx->diags, &mdiag);
    }
    if (rc != VELO_SUCCESS) {
        load_fail(ctx, diag, rc, path, mdiag.line, mdiag.col, mdiag.msg);
        velo_ast_free(f.ast);
        velo_token_list_destroy(&f.toks);
        free(path);
        return rc;
    }

    /* A module's index becomes its `mod_id`, a uint16_t. Refuse past that
     * rather than let the cast wrap: module 65536 would silently alias module 0
     * — the MAIN module — and quietly hand an unrelated file's declarations its
     * scope. Unreachable in practice; a wrapped scope would not be. */
    if (ctx->count > UINT16_MAX) {
        load_fail(ctx, diag, VELO_ERROR_LANG_NAME, path, 0, 0,
                  "too many modules on the import graph");
        velo_ast_free(f.ast);
        velo_token_list_destroy(&f.toks);
        free(f.path);
        return VELO_ERROR_LANG_NAME;
    }
    if (!ctx->tests && !ctx->keep_tests) {
        drop_tests(f.ast);
    }
    /* Register BEFORE walking imports so a cycle back to this file is a hit. */
    if (ctx->count == ctx->cap) {
        size_t newcap = ctx->cap == 0 ? 4 : ctx->cap * 2;
        loaded_file_t *grown =
            realloc(ctx->files, newcap * sizeof(loaded_file_t));
        if (grown == NULL) {
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            velo_ast_free(f.ast);
            velo_token_list_destroy(&f.toks);
            free(f.path); /* not yet registered — reap it here */
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        ctx->files = grown;
        ctx->cap = newcap;
    }
    size_t self = ctx->count;
    ctx->files[ctx->count++] = f;

    /* Walk `from X import …` nodes: load X, validate the named imports. The
     * per-file AST nodes are heap-stable across a ctx->files realloc (only the
     * array of file records moves), so `ast` stays valid. */
    velo_ast_node_t *ast = ctx->files[self].ast;
    for (size_t i = 0; i < ast->items.count; i++) {
        if (ast->items.items[i]->kind != VELO_AST_IMPORT) {
            continue;
        }
        char *want = NULL;
        size_t want_len = 0;
        rc = import_module_path(ctx, self, ast, i, &want, &want_len, diag);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
        /* A `from <package> import …` rewrite replaced the node. */
        velo_ast_node_t *imp = ast->items.items[i];
        char *child = resolve_module(ctx, want, want_len);
        if (child == NULL) {
            free(want);
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        if (import_is_retired_nullable(imp, child)) {
            free(want);
            free(child);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path,
                      imp->line, imp->col,
                      "there is no `nullable` module: velo spells an optional "
                      "`T | None`, not `Nullable[T]`");
            return VELO_ERROR_LANG_NAME;
        }
        rc = check_internal_module(ctx, self, self_name, imp, want, want_len,
                                   child, diag);
        if (rc != VELO_SUCCESS) {
            free(want);
            free(child);
            return rc;
        }
        int cidx = loader_find_loaded(ctx, child);
        if (cidx < 0) {
            size_t clen = strlen(child);
            char *dup = malloc(clen + 1);
            if (dup == NULL) {
                free(want);
                free(child);
                loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                                "out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            memcpy(dup, child, clen + 1);
            ctx->pending_name = want;
            rc = loader_load_one(ctx, dup, diag); /* frees dup */
            if (rc != VELO_SUCCESS) {
                free(want);
                free(child);
                return rc;
            }
            cidx = loader_find_loaded(ctx, child);
        }
        free(child);
        if (cidx < 0) {
            /* Unreachable: loader_load_one registers a file before it returns,
             * so a successful load is always found. Guarded because the
             * alternative is indexing files[-1] on a future change to that
             * invariant. */
            free(want);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path,
                      imp->line, imp->col,
                      "imported module was not registered by the loader");
            return VELO_ERROR_LANG_NAME;
        }
        /* The file's canonical name: every import of it spells this one
         * string (one path per name, so the first import's spelling is it). */
        loaded_file_t *cf = &ctx->files[cidx];
        if (cf->name == NULL) {
            cf->name = want;
            if (velo_ast_module_path_head(want, (uint32_t)want_len) > 0) {
                cf->c_name =
                    velo_mangle_module_path(want, want_len, &cf->c_name_len);
                if (cf->c_name == NULL) {
                    loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                                    "out of memory");
                    return VELO_ERROR_OUT_OF_MEMORY;
                }
            }
        } else {
            free(want);
        }
        imp->text = cf->name;
        imp->text_len = (uint32_t)strlen(cf->name);
        imp->c_path = cf->c_name;
        imp->c_path_len = (uint32_t)cf->c_name_len;
        /* Which module this import pulls FROM. Resolving a module name to an id
         * is the loader's alone — it is the only pass that sees the import
         * graph — so it is recorded here, on the node the merge carries. */
        imp->import_from = (uint16_t)cidx;
        const velo_ast_node_t *cast = ctx->files[cidx].ast;
        /* A test module is no dependency: nothing but the runner `velo
         * --test` writes imports it, so it is in no program's graph. */
        if (velo_ast_path_is_test_module(cf->name, strlen(cf->name)) &&
            !(ctx->tests && self == 0)) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "module '%.*s' holds tests: only `velo --test` runs it, "
                     "and no module imports it",
                     (int)imp->text_len, imp->text);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME, ctx->files[self].path,
                      imp->line, imp->col, msg);
            return VELO_ERROR_LANG_NAME;
        }
        /* Importing a `@deprecated` module warns — once, at the import, which
         * is where the dependency is declared and where it is actionable (its
         * tasks do NOT each warn at their call sites). A module imported by
         * several others is warned about once per import statement, not once
         * per load: every importer hears it, and the dedup above is about
         * parsing, not about diagnostics. */
        if (!velo_lang_meta_warn_module_use(cast, imp->text, imp->text_len,
                                            diag_path(ctx->files[self].path),
                                            imp->line, imp->col, ctx->diags)) {
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        /* Validate each imported name exists in the loaded module. The fault is
         * in the file that WROTE the import, which is not necessarily the entry
         * file (an imported module may import too). */
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            if (!loader_module_declares(cast, nm->text, nm->text_len)) {
                char msg[256];
                snprintf(msg, sizeof(msg), "module '%.*s' has no '%.*s'",
                         (int)imp->text_len, imp->text, (int)nm->text_len,
                         nm->text);
                load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                          ctx->files[self].path, nm->line, nm->col, msg);
                return VELO_ERROR_LANG_NAME;
            }
            /* A PRIVATE (`_name`) declaration is module-private: it cannot be
             * imported by name (nor `_name as x`, since nm->text is the real
             * name), only reached from its own module. Its own message —
             * "has no" would be a lie, the name IS declared. */
            if (velo_ast_name_is_private(nm->text, nm->text_len) &&
                !test_reaches_private(ctx, self, ctx->files[cidx].path)) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "'%.*s' is private to module '%.*s' (a leading '_' "
                         "means module-private)",
                         (int)nm->text_len, nm->text, (int)imp->text_len,
                         imp->text);
                load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                          ctx->files[self].path, nm->line, nm->col, msg);
                return VELO_ERROR_LANG_NAME;
            }
        }
    }
    /* Every import of this file is resolved, so its package paths fold now
     * (`gpu.cuda.launch` -> qualifier `gpu.cuda`, member `launch`). */
    velo_ast_fold_module_paths(&ctx->files[self].ast, ctx->files[self].ast, -1);
    if (ctx->files[self].path != NULL &&
        strcmp(ctx->files[self].path, "<time>") == 0) {
        velo_ast_lower_own_sleep(ctx->files[self].ast);
    }
    for (size_t a = 0; a < ast->actions.count; a++) {
        velo_ast_fold_module_paths(&ast->actions.items[a], ast, -1);
    }
    return VELO_SUCCESS;
}

bool
loader_list_append(velo_ast_list_t *list, velo_ast_node_t *child)
{
    if (list->count == list->cap) {
        size_t cap = list->cap == 0 ? 4 : list->cap * 2;
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)list->items, cap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        list->items = grown;
        list->cap = cap;
    }
    list->items[list->count++] = child;
    return true;
}

/* The import by which module @p from names module @p target, or NULL.
 *
 * MESSAGE-ONLY: velo_ast_visible_from decides whether there IS a collision;
 * this only says which import to point at, so a miss makes a diagnostic vaguer
 * and never wrong. Prefers a `*` import when a module has both, because the
 * wildcard is the one that does not list what it brings — it is the import a
 * reader cannot see the collision in, so it is the one worth naming. */
static const velo_ast_node_t *
collide_import_of(velo_ast_node_t *const *items, size_t n, uint16_t from,
                  uint16_t target)
{
    const velo_ast_node_t *via = NULL;
    for (size_t k = 0; k < n; k++) {
        const velo_ast_node_t *imp = items[k];
        if (imp->kind == VELO_AST_IMPORT && imp->mod_id == from &&
            imp->import_from == target) {
            via = imp;
            if (imp->items.count == 0) {
                break;
            }
        }
    }
    return via;
}

/* The merged items bucketed by (kind class, name), each bucket a chain in ITEM
 * order, so "the other declarations of this name" is a chain walk, not a scan
 * of every item per declaration. A bucket may hold unrelated names: the readers
 * compare kind and name themselves. */
typedef struct merge_names {
    int *head;       /**< nbuckets: first item index of the bucket, -1 empty */
    int *tail;       /**< nbuckets: last item index */
    int *next;       /**< per item: the next later item in its bucket, -1 */
    size_t nbuckets; /**< a power of two */
} merge_names_t;

static size_t
merge_names_bucket(const merge_names_t *mn, const velo_ast_node_t *d)
{
    /* A const, a task and a struct share a class: they clash by name
     * (merge_kinds_clash), so they must share a chain. */
    velo_ast_kind_t k = d->kind;
    if (k == VELO_AST_CONST_DECL || k == VELO_AST_STRUCT_DECL) {
        k = VELO_AST_TASK_DECL;
    }
    uint32_t h = 2166136261u ^ (uint32_t)k;
    for (uint32_t i = 0; i < d->text_len; i++) {
        h = (h ^ (unsigned char)d->text[i]) * 16777619u;
    }
    return (size_t)h & (mn->nbuckets - 1);
}

static bool
merge_names_init(merge_names_t *mn, size_t total)
{
    size_t nb = 16;
    while (nb < total * 2) {
        nb *= 2;
    }
    mn->nbuckets = nb;
    mn->head = malloc(nb * sizeof(int));
    mn->tail = malloc(nb * sizeof(int));
    mn->next = malloc((total + 1) * sizeof(int));
    if (mn->head == NULL || mn->tail == NULL || mn->next == NULL) {
        free(mn->head);
        free(mn->tail);
        free(mn->next);
        return false;
    }
    for (size_t b = 0; b < nb; b++) {
        mn->head[b] = -1;
        mn->tail[b] = -1;
    }
    return true;
}

static void
merge_names_free(merge_names_t *mn)
{
    free(mn->head);
    free(mn->tail);
    free(mn->next);
}

static void
merge_names_add(merge_names_t *mn, const velo_ast_node_t *d, size_t idx)
{
    size_t b = merge_names_bucket(mn, d);
    mn->next[idx] = -1;
    if (mn->tail[b] >= 0) {
        mn->next[mn->tail[b]] = (int)idx;
    } else {
        mn->head[b] = (int)idx;
    }
    mn->tail[b] = (int)idx;
}

/* Do two same-named declarations of these kinds mean two things at one name?
 * Always for one kind; a const also against a task or a struct (a read gives
 * the const, a call or construction the other). */
static bool
merge_kinds_clash(velo_ast_kind_t a, velo_ast_kind_t b)
{
    if (a == b) {
        return true;
    }
    if (a == VELO_AST_CONST_DECL || b == VELO_AST_CONST_DECL) {
        velo_ast_kind_t other = a == VELO_AST_CONST_DECL ? b : a;
        return other == VELO_AST_TASK_DECL || other == VELO_AST_STRUCT_DECL;
    }
    return false;
}

/* Merge every loaded file's task/struct decls into one PROGRAM (files[0] is the
 * main module, supplying the program docstring). Imported tasks are tagged with
 * their module's docstring for provenance inheritance. Rejects a name that any
 * one module can see two declarations of. */
static velo_error_code_t
merge_program(load_ctx_t *ctx, velo_ast_node_t **out_merged,
              velo_lang_eval_diag_t *diag)
{
    /* This count SIZES items[] below, and the fill loop's whitelist must match
     * it exactly: count fewer kinds than the fill accepts and the merge writes
     * past the end of the array. Adding `const` here and not there cost a heap
     * corruption that surfaced as a segfault in the VM's compile pass, a whole
     * phase away from the loader. Keep the two lists identical — a kind belongs
     * in both or neither. */
    size_t total = 0;
    for (size_t f = 0; f < ctx->count; f++) {
        const velo_ast_node_t *ast = ctx->files[f].ast;
        for (size_t i = 0; i < ast->items.count; i++) {
            velo_ast_kind_t k = ast->items.items[i]->kind;
            if (k == VELO_AST_TASK_DECL || k == VELO_AST_STRUCT_DECL ||
                k == VELO_AST_PROTOCOL_DECL || k == VELO_AST_ENUM_DECL ||
                k == VELO_AST_SUM_DECL || k == VELO_AST_REFINE_DECL ||
                k == VELO_AST_CONST_DECL || k == VELO_AST_IMPORT) {
                total++;
            }
        }
    }

    velo_ast_node_t *merged = calloc(1, sizeof(*merged));
    /* items is a pointer-to-pointer array; cast both directions explicitly
     * (clang-tidy flags a multilevel void*<->T** conversion), as parser.c does.
     */
    velo_ast_node_t **items =
        total > 0 ? (velo_ast_node_t **)calloc(total, sizeof(velo_ast_node_t *))
                  : NULL;
    if (merged == NULL || (total > 0 && items == NULL)) {
        free(merged);
        free((void *)items);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    merge_names_t names;
    if (!merge_names_init(&names, total)) {
        free(merged);
        free((void *)items);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    merged->kind = VELO_AST_PROGRAM;
    merged->line = 1;
    merged->col = 1;
    merged->aux = -1;
    merged->doc = ctx->files[0].ast->doc; /* main module's docstring */
    merged->doc_len = ctx->files[0].ast->doc_len;
    /* Only the main module's: an import's license does not relabel the unit. */
    merged->spdx = ctx->files[0].ast->spdx;
    merged->spdx_len = ctx->files[0].ast->spdx_len;
    /* …and its `@` attributes, BORROWED like the items below (the main module's
     * AST owns them). velo_lang_loaded_free frees the merged node shallowly, so
     * it must never be handed to velo_ast_free — the same contract the borrowed
     * item pointers already impose. Only the main module's: an imported one's
     * attributes were applied when it was loaded. */
    merged->metas = ctx->files[0].ast->metas;

    size_t n = 0;
    for (size_t f = 0; f < ctx->count; f++) {
        velo_ast_node_t *ast = ctx->files[f].ast;
        for (size_t i = 0; i < ast->items.count; i++) {
            velo_ast_node_t *d = ast->items.items[i];
            /* An IMPORT node is carried into the merged program — the ONE thing
             * that survives of a module boundary. It declares nothing, and
             * every top-level walk (both backends, every checker pass) already
             * filters by decl kind and skips it, so carrying it costs them
             * nothing. What it buys: the checker can rebuild the visibility
             * matrix from the PROGRAM alone, so velo_lang_run_vm /
             * velo_lang_codegen_c — which re-check with only the program node,
             * self-sufficient by contract — scope names exactly as the driver's
             * check does. A side table from the loader could not reach them. */
            if (d->kind == VELO_AST_IMPORT) {
                d->mod_id = (uint16_t)f;
                items[n++] = d;
                continue;
            }
            /* A WHITELIST, so a new declaration kind is dropped SILENTLY until
             * it is named here — the merged program simply would not contain
             * it, and the first symptom is "unbound name" at a use site, a long
             * way from the cause. */
            if (d->kind != VELO_AST_TASK_DECL &&
                d->kind != VELO_AST_STRUCT_DECL &&
                d->kind != VELO_AST_PROTOCOL_DECL &&
                d->kind != VELO_AST_ENUM_DECL && d->kind != VELO_AST_SUM_DECL &&
                d->kind != VELO_AST_REFINE_DECL &&
                d->kind != VELO_AST_CONST_DECL) {
                continue;
            }
            /* The declaring module, stamped for EVERY module (0 = main), on
             * every decl kind — unlike mod_doc, which is TASK_DECL-only and
             * leaves the main module's NULL. A struct's methods are stamped
             * with it too, below, since they are TASK_DECL nodes that resolve
             * names in their own module's scope. */
            d->mod_id = (uint16_t)f;
            /* Reject a name ONE MODULE declares twice.
             *
             * Two MODULES may now each declare `hypot`: the C symbol
             * carries the declaring module, and the scope rule below keeps at
             * most one of them visible to anyone. This loop rejects only a
             * redeclaration inside ONE module (two `task foo` in one file) and
             * names the redeclaration's file, so a collision your code caused
             * blames your code, not a library merged after it. */
            for (int j = names.head[merge_names_bucket(&names, d)]; j >= 0;
                 j = names.next[j]) {
                assert((size_t)j < n && items[j] != NULL);
                if (items[j]->mod_id == d->mod_id &&
                    items[j]->kind == d->kind &&
                    items[j]->text_len == d->text_len &&
                    memcmp(items[j]->text, d->text, d->text_len) == 0) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "'%.*s' is already declared in this module, at "
                             "line %u",
                             (int)d->text_len, d->text, items[j]->line);
                    /* The position is the REDECLARATION — the second one, which
                     * is the one to delete. Both are this module's now, so the
                     * file is unambiguous. */
                    load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                              ctx->files[f].path, d->line, d->col, msg);
                    merge_names_free(&names);
                    free((void *)items);
                    free(merged);
                    return VELO_ERROR_LANG_NAME;
                }
            }
            /* An imported module's task inherits ITS module's provenance — the
             * docstring's tags, and the module's `@deprecated` attribute: a
             * deprecated module deprecates the tasks it exports, so each says
             * so in its own velo_task_info_t (the compiler reads mod_dep).
             *
             * A struct's METHODS are tagged the same way: they are TASK_DECL
             * nodes too, and without this they would fall back to the *main*
             * module's provenance — the merged program's — rather than the
             * module they were actually written in. */
            if (f > 0 && d->kind == VELO_AST_TASK_DECL) {
                d->mod_doc = ast->doc;
                d->mod_doc_len = ast->doc_len;
                d->mod_dep = velo_lang_meta_deprecated(ast, &d->mod_dep_len);
            } else if (d->kind == VELO_AST_PROTOCOL_DECL && d->b != NULL) {
                /* A protocol's method SIGNATURES (body-less TASK_DECLs) name
                 * types in this module too, and are resolved lazily when a
                 * receiver's method is reached through the protocol — under the
                 * signature's own id, which is why only the signature carries
                 * one and its parameters do not. */
                for (size_t mi = 0; mi < d->b->items.count; mi++) {
                    d->b->items.items[mi]->mod_id = (uint16_t)f;
                }
            } else if (d->kind == VELO_AST_STRUCT_DECL) {
                /* A FIELD's annotation names a type in the module that declared
                 * the struct, and it is resolved LAZILY — at whatever use site
                 * reaches it, which is usually an importer's (`o.i.v`). By then
                 * field_type holds nothing but the field, so the id has to ride
                 * on the field itself. */
                for (size_t fi = 0; fi < d->items.count; fi++) {
                    d->items.items[fi]->mod_id = (uint16_t)f;
                }
                for (size_t mi = 0; d->b != NULL && mi < d->b->items.count;
                     mi++) {
                    velo_ast_node_t *md = d->b->items.items[mi];
                    /* A method resolves names in the module that WROTE it, so
                     * it needs the id on every module — while the provenance
                     * beside it stays f > 0 (the main module's tasks inherit
                     * the merged program's docstring, which is its own). Its
                     * signature is re-resolved lazily at each call site, in
                     * THIS id's scope — its params need none of their own. */
                    md->mod_id = (uint16_t)f;
                    if (f > 0) {
                        md->mod_doc = ast->doc;
                        md->mod_doc_len = ast->doc_len;
                        md->mod_dep =
                            velo_lang_meta_deprecated(ast, &md->mod_dep_len);
                    }
                }
            } else if (d->kind == VELO_AST_ENUM_DECL) {
                /* An enum's METHODS are TASK_DECL nodes too, and
                 * are stamped the same reason and the same way a struct's
                 * are, above — a method resolves names in the module that
                 * WROTE it. An enum's own MEMBERS need no such stamp: they
                 * are bare int-valued IDENTs with no type annotation to
                 * resolve lazily (unlike a struct field). */
                for (size_t mi = 0; d->b != NULL && mi < d->b->items.count;
                     mi++) {
                    velo_ast_node_t *md = d->b->items.items[mi];
                    md->mod_id = (uint16_t)f;
                    if (f > 0) {
                        md->mod_doc = ast->doc;
                        md->mod_doc_len = ast->doc_len;
                        md->mod_dep =
                            velo_lang_meta_deprecated(ast, &md->mod_dep_len);
                    }
                }
            } else if (d->kind == VELO_AST_SUM_DECL) {
                /* A sum's VARIANTS (`type X = A | B`) are bare IDENTs naming
                 * a struct in the module that declared the sum — resolved
                 * lazily, at whatever use site reaches them (codegen's
                 * cross-module boundary-copyability walk, `find_struct_by_
                 * name(cg, v->mod_id, ...)`, is exactly such a site), so the
                 * id has to ride on each variant ident itself, the same
                 * reason a struct FIELD's annotation carries one two arms up.
                 * Every other decl kind here stamps its children (a struct's
                 * fields, a protocol's signatures, an enum's methods), and so
                 * must a sum: else a sum declared in a NON-main module reads
                 * every variant's `mod_id` as 0 (main) — invisible for a
                 * same-module or main-module sum (0 was already the right
                 * answer there), and invisible again for every VM/checker path
                 * that resolves a sum's variant by walking
                 * `find_struct_by_name`-equivalent MODULE-QUALIFIED lookups
                 * keyed on the SUM DECL's own `mod_id` rather than the variant
                 * ident's — this is the one reader that keys on the variant's
                 * own id instead. The checker's variant pass re-stamps a
                 * QUALIFIED variant (`mod.Name`) with its struct's module,
                 * so a diagnostic about one is raised on the sum node. */
                for (size_t vi = 0; vi < d->items.count; vi++) {
                    d->items.items[vi]->mod_id = (uint16_t)f;
                }
            }
            merge_names_add(&names, d, n);
            items[n++] = d;
        }
    }
    merged->items.items = items;
    merged->items.count = n;
    merged->items.cap = total;
    /* The checks below ask reachable_as and visible_from of the finished
     * import list; nothing adds or removes an import until they end. */
    velo_ast_import_index_t *imports = velo_ast_import_scope_begin(merged);

    /* NO MODULE MAY SEE TWO DECLARATIONS OF ONE NAME.
     *
     * This is what lets the loader drop the cross-module reject without
     * anything having to CHOOSE. Six scoped lookups (sig_lookup, struct_lookup,
     * const_lookup, enum_lookup, protocol_lookup, sum_lookup) each return the
     * FIRST visible match in their table, which is sound only while at most one
     * can be visible. Rejecting the collision keeps that invariant exactly as
     * it was; the alternative — "your own module wins" — would make two visible
     * and let MERGE ORDER pick, which reads correct while resting on nothing.
     * The strict rule for the user and the small change in the compiler are the
     * same fact: nothing has to decide.
     *
     * ANY module, not just one that declares a name it also imports — that
     * narrower rule was this pass's first version and it left the invariant
     * broken in the case it was written to protect. `from m1 import pick`
     * beside `from m2 import pick` declares nothing, so nothing anchored the
     * check; two `pick` were visible from main and the FIRST won, silently, by
     * merge order. Rejected at f64f2ee, silently ambiguous after. The rule is
     * about what a module can SEE; who declared it is not part of the question.
     *
     * Runs AFTER the merge, not inside the loop above, because the question
     * needs the finished import list: an import is only carried into `items` as
     * its file is read.
     *
     * The DECISION is velo_ast_visible_from's, the one copy of the rule. The
     * scans below are for the MESSAGE only — which import did it, and was it a
     * `*` — so if one fails to find its import the diagnostic gets vaguer and
     * never wrong. */
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *d = items[i];
        if (d->kind == VELO_AST_IMPORT) {
            continue;
        }
        for (int jn = names.next[i]; jn >= 0; jn = names.next[jn]) {
            const velo_ast_node_t *o = items[jn];
            if (!merge_kinds_clash(o->kind, d->kind) ||
                o->mod_id == d->mod_id || o->text_len != d->text_len ||
                memcmp(o->text, d->text, d->text_len) != 0) {
                continue;
            }
            /* Two modules declaring one name is LEGAL now — until some module
             * can see both of them. */
            uint16_t at = 0;
            bool clash = false;
            for (size_t k = 0; k < ctx->count && !clash; k++) {
                if (velo_ast_visible_from(merged, (uint16_t)k, d) &&
                    velo_ast_visible_from(merged, (uint16_t)k, o)) {
                    at = (uint16_t)k;
                    clash = true;
                }
            }
            if (!clash) {
                continue;
            }
            /* Which one is the seeing module's own, if either. */
            const velo_ast_node_t *mine = d->mod_id == at   ? d
                                          : o->mod_id == at ? o
                                                            : NULL;
            const velo_ast_node_t *other = mine == d ? o : d;
            char msg[256];
            const velo_ast_node_t *site = mine != NULL ? mine : NULL;
            if (mine != NULL) {
                /* It declared one and imported the other. */
                const velo_ast_node_t *via =
                    collide_import_of(items, n, at, other->mod_id);
                if (via != NULL && via->items.count == 0) {
                    snprintf(msg, sizeof(msg),
                             "rename it, or import from '%.*s' by name: '%.*s' "
                             "is declared here and '*' also brings it in",
                             (int)via->text_len, via->text, (int)mine->text_len,
                             mine->text);
                } else if (via != NULL) {
                    snprintf(msg, sizeof(msg),
                             "rename one of them: '%.*s' is declared here and "
                             "also imported from '%.*s'",
                             (int)mine->text_len, mine->text,
                             (int)via->text_len, via->text);
                } else {
                    snprintf(msg, sizeof(msg),
                             "rename it: '%.*s' is declared here and also "
                             "imported",
                             (int)mine->text_len, mine->text);
                }
            } else {
                /* It imported BOTH. Neither is its own to rename, so the fix
                 * is on the imports — say which two modules disagree. */
                const velo_ast_node_t *va =
                    collide_import_of(items, n, at, d->mod_id);
                const velo_ast_node_t *vb =
                    collide_import_of(items, n, at, o->mod_id);
                site = vb != NULL ? vb : va;
                if (va != NULL && vb != NULL) {
                    snprintf(msg, sizeof(msg),
                             "import only the one you mean: '%.*s' is imported "
                             "from both '%.*s' and '%.*s'",
                             (int)d->text_len, d->text, (int)va->text_len,
                             va->text, (int)vb->text_len, vb->text);
                } else {
                    snprintf(msg, sizeof(msg),
                             "import only the one you mean: '%.*s' is imported "
                             "from two modules",
                             (int)d->text_len, d->text);
                }
            }
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                      at < ctx->count ? ctx->files[at].path : NULL,
                      site != NULL ? site->line : 0,
                      site != NULL ? site->col : 0, msg);
            velo_ast_import_scope_end(imports);
            merge_names_free(&names);
            free((void *)items);
            free(merged);
            return VELO_ERROR_LANG_NAME;
        }
    }

    /* A dotted module QUALIFIER — `import X` (qualifier X) or `import X as Y`
     * (qualifier Y) — must be unambiguous within its module. The qualifier is
     * what a reader writes before the dot (velo_ast_import_qualifier owns the
     * choice); `imp->text` stays the real module name, so these checks are on
     * the alias when there is one. Two checks:
     *   (A) it must not share its name with a DECLARATION the module can see:
     *       `Q.member` and a bare `Q` (a task/struct/enum/…) would both be
     *       spelled Q, and the ATTR resolution cannot say which the base means.
     *       A local `Q` is fine — it shadows the qualifier in its own scope,
     * the guard the ATTR case already applies (sym_find == NULL) — so this is
     *       only top-level declarations. `import X as Y` is the escape hatch.
     *   (B) two dotted imports in one module must not bind the SAME qualifier
     * to DIFFERENT modules (`import a as m` + `import b as m`, or `import a` +
     *       `import b as a`): `m.member` would resolve by import order,
     * silently. Same qualifier to the SAME module is a harmless redundant
     * import. */
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *imp = items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen);
        /* The local name a qualifier binds: a package qualifier `gpu.cuda`
         * binds its head `gpu`. */
        uint32_t qhead = velo_ast_module_path_head(q, qlen);
        uint32_t qbind = qhead > 0 ? qhead : qlen;
        for (size_t j = 0; j < n; j++) {
            const velo_ast_node_t *d = items[j];
            /* reachable_as, not a bare real-name match: the qualifier q must
             * not name a declaration reachable under q — whether by its own
             * name OR a `from Y import Z as q` alias (else bare `q` means the
             * aliased decl and `q.member` the module, the ambiguity this
             * forbids). */
            if (d->kind == VELO_AST_IMPORT ||
                !velo_ast_reachable_as(merged, imp->mod_id, d, q, qbind)) {
                continue;
            }
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "'%.*s' names an imported module here; a declaration "
                     "cannot share its name — rename the declaration",
                     (int)qbind, q);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                      imp->mod_id < ctx->count ? ctx->files[imp->mod_id].path
                                               : NULL,
                      imp->line, imp->col, msg);
            velo_ast_import_scope_end(imports);
            merge_names_free(&names);
            free((void *)items);
            free(merged);
            return VELO_ERROR_LANG_NAME;
        }
        for (size_t j = i + 1; j < n; j++) {
            const velo_ast_node_t *o = items[j];
            if (o->kind != VELO_AST_IMPORT || !o->flag ||
                o->mod_id != imp->mod_id ||
                o->import_from == imp->import_from) {
                continue; /* not a dotted sibling, or the SAME module
                           * (redundant)
                           */
            }
            const char *oq = NULL;
            uint32_t oqlen = 0;
            velo_ast_import_qualifier(o, &oq, &oqlen);
            uint32_t ohead = velo_ast_module_path_head(oq, oqlen);
            /* The same qualifier twice, or a one-word qualifier that is the
             * other's package head (`import gpu.cuda as gpu` beside `import
             * gpu.metal`: `gpu.metal.x` could be member `metal` of the
             * aliased module). Two package paths sharing a head do not
             * clash: `gpu.cuda` and `gpu.metal` are told apart whole. */
            bool same = oqlen == qlen && memcmp(oq, q, qlen) == 0;
            bool head_clash =
                (qhead == 0 && ohead == qlen && memcmp(oq, q, qlen) == 0) ||
                (ohead == 0 && qhead == oqlen && memcmp(oq, q, oqlen) == 0);
            if (!same && !head_clash) {
                continue;
            }
            uint32_t shown = same ? qlen : qhead == 0 ? qlen : oqlen;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "the module qualifier '%.*s' is bound to two different "
                     "modules here — give one a distinct alias (import X as Y)",
                     (int)shown, q);
            load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                      o->mod_id < ctx->count ? ctx->files[o->mod_id].path
                                             : NULL,
                      o->line, o->col, msg);
            velo_ast_import_scope_end(imports);
            merge_names_free(&names);
            free((void *)items);
            free(merged);
            return VELO_ERROR_LANG_NAME;
        }
    }

    /* A `from X import y as z` LOCAL name z must be unambiguous in its module.
     * The real-name collision loop above catches two UNALIASED same-name
     * imports; this catches z colliding with something the module can also
     * reach under z — a local decl, an unaliased import, or another alias.
     * Without it, a bare `z` would resolve by scan order, silently
     * (velo_ast_reachable_as returns the first). Same-kind only, mirroring the
     * loop above (a local name used for two DIFFERENT kinds resolves through
     * different lookups). */
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *imp = items[i];
        /* Only a `from X import …` (flat) import aliases names; the
         * synthetic prelude import's aliases hold the reserved run, so no
         * other binding can collide with them. */
        if (imp->kind != VELO_AST_IMPORT || imp->flag || imp->derived) {
            continue;
        }
        for (size_t it = 0; it < imp->items.count; it++) {
            const velo_ast_node_t *item = imp->items.items[it];
            if (item->a == NULL) {
                continue; /* unaliased — handled by the real-name loop */
            }
            /* The decl this alias names: real name item->text in import_from.
             */
            const velo_ast_node_t *target = NULL;
            for (size_t j = 0; j < n; j++) {
                const velo_ast_node_t *d = items[j];
                if (d->kind != VELO_AST_IMPORT &&
                    d->mod_id == imp->import_from &&
                    d->text_len == item->text_len &&
                    memcmp(d->text, item->text, item->text_len) == 0) {
                    target = d;
                    break;
                }
            }
            if (target == NULL) {
                continue; /* unresolved import name — reported elsewhere */
            }
            for (size_t j = 0; j < n; j++) {
                const velo_ast_node_t *e = items[j];
                if (e == target || e->kind != target->kind ||
                    !velo_ast_reachable_as(merged, imp->mod_id, e,
                                           item->a->text, item->a->text_len)) {
                    continue;
                }
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "the name '%.*s' is bound by an alias here but also "
                         "names another declaration in this module — pick a "
                         "distinct alias",
                         (int)item->a->text_len, item->a->text);
                load_fail(ctx, diag, VELO_ERROR_LANG_NAME,
                          imp->mod_id < ctx->count
                              ? ctx->files[imp->mod_id].path
                              : NULL,
                          item->a->line, item->a->col, msg);
                velo_ast_import_scope_end(imports);
                merge_names_free(&names);
                free((void *)items);
                free(merged);
                return VELO_ERROR_LANG_NAME;
            }
        }
    }

    velo_ast_import_scope_end(imports);
    merge_names_free(&names);

    /* CHECKED actions (`@compile_assert`) are carried — from EVERY module —
     * because their condition needs the type environment, which exists only
     * for the merged program (the type checker's own pass evaluates them).
     * The fired-where-read diagnostics are NOT carried: they fired above, per
     * file, and carrying one would fire it twice. Borrowed like the items;
     * only the array is owned (velo_lang_loaded_free frees it). */
    size_t nact = 0;
    for (size_t f = 0; f < ctx->count; f++) {
        const velo_ast_node_t *ast = ctx->files[f].ast;
        for (size_t i = 0; i < ast->actions.count; i++) {
            if (velo_lang_meta_action_checked(ast->actions.items[i])) {
                nact++;
            }
        }
    }
    if (nact > 0) {
        velo_ast_node_t **acts =
            (velo_ast_node_t **)calloc(nact, sizeof(velo_ast_node_t *));
        if (acts == NULL) {
            free((void *)items);
            free(merged);
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        for (size_t f = 0; f < ctx->count; f++) {
            const velo_ast_node_t *ast = ctx->files[f].ast;
            for (size_t i = 0; i < ast->actions.count; i++) {
                /* The count bound repeats the counting pass's predicate; it is
                 * a provable write bound, not a branch that can be taken. */
                if (merged->actions.count < nact &&
                    velo_lang_meta_action_checked(ast->actions.items[i])) {
                    /* A checked action's condition names types from the module
                     * that WROTE it (`@compile_assert(@has_field(Priv, …))`),
                     * and it is evaluated later, against the merged program —
                     * by which point only this id says whose scope to use. */
                    ast->actions.items[i]->mod_id = (uint16_t)f;
                    acts[merged->actions.count++] = ast->actions.items[i];
                }
            }
        }
        merged->actions.items = acts;
        merged->actions.cap = nact;
    }

    /* THE MODULE PATH TABLE, so a diagnostic about an imported declaration
     * names the file it is actually in. A diagnostic reported
     * against the MAIN file with the imported file's line and column
     * would be a wrong path AND a plausible-looking wrong line, worse than
     * an obviously missing one. It rides the program because the backends
     * re-check with only that node (see velo_ast_node.mod_paths).
     *
     * Borrowed pointers into files[], which outlives the merged program by
     * velo_lang_loaded_t's contract; the array itself is owned by ctx so it is
     * released with the rest of the loader's internals. */
    /* The count guard is the analyzer's, not a real case — a successful load
     * has at least the main file — but a zero-file program has no table to
     * hand over, and a NULL one already reads as "attribute nothing", so the
     * two answers coincide. */
    ctx->mod_paths =
        ctx->count > 0
            ? (const char **)calloc(ctx->count, sizeof(*ctx->mod_paths))
            : NULL;
    if (ctx->count > 0 && ctx->mod_paths == NULL) {
        /* The same shallow teardown the acts-allocation failure above does:
         * the merged program BORROWS its declarations, so only its own two
         * blocks are ours to release. */
        free((void *)merged->actions.items);
        free((void *)items);
        free(merged);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    for (size_t f = 0; f < ctx->count; f++) {
        ctx->mod_paths[f] = ctx->files[f].path;
    }
    merged->mod_paths = ctx->mod_paths;
    merged->nmod_paths = ctx->count;
    merged->test_runner = ctx->tests;
    merged->test_siblings = ctx->keep_tests;

    *out_merged = merged;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_load_file(const char *path, velo_lang_loaded_t *out,
                    velo_lang_eval_diag_t *diag)
{
    return velo_lang_load_file_diags(path, out, NULL, diag);
}

static velo_error_code_t load_file_diags_untimed(
    const char *path, const char *extra_root, const char *source, size_t len,
    bool tests, bool keep_tests, velo_lang_loaded_t *out,
    velo_lang_diag_list_t *diags, velo_lang_eval_diag_t *diag);

typedef struct {
    const char *path;
    const char *extra_root;
    const char *source;
    size_t len;
    velo_lang_loaded_t *out;
    velo_lang_diag_list_t *diags;
    velo_lang_eval_diag_t *diag;
    velo_error_code_t rc;
    bool tests;
    bool keep_tests;
} load_call_t;

/* Timed under VELO_CHECK_STATS (checkstats.h). */
static void
load_call(void *arg)
{
    load_call_t *c = arg;
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_LOAD);
    c->rc = load_file_diags_untimed(c->path, c->extra_root, c->source, c->len,
                                    c->tests, c->keep_tests, c->out, c->diags,
                                    c->diag);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_LOAD);
}

velo_error_code_t
velo_lang_load_file_diags(const char *path, velo_lang_loaded_t *out,
                          velo_lang_diag_list_t *diags,
                          velo_lang_eval_diag_t *diag)
{
    load_call_t c = {.path = path,
                     .out = out,
                     .diags = diags,
                     .diag = diag,
                     .rc = VELO_SUCCESS};
    velo_lang_front_stack_call(load_call, &c);
    return c.rc;
}

velo_error_code_t
velo_lang_load_source_diags(const char *path, const char *source, size_t len,
                            velo_lang_loaded_t *out,
                            velo_lang_diag_list_t *diags,
                            velo_lang_eval_diag_t *diag)
{
    load_call_t c = {.path = path,
                     .source = source,
                     .len = len,
                     .out = out,
                     .diags = diags,
                     .diag = diag,
                     .rc = VELO_SUCCESS};
    velo_lang_front_stack_call(load_call, &c);
    return c.rc;
}

velo_error_code_t
velo_lang_load_rooted(const char *path, const char *extra_root,
                      const char *source, size_t len, velo_lang_loaded_t *out,
                      velo_lang_diag_list_t *diags, velo_lang_eval_diag_t *diag)
{
    load_call_t c = {.path = path,
                     .extra_root = extra_root,
                     .source = source,
                     .len = len,
                     .out = out,
                     .diags = diags,
                     .diag = diag,
                     .rc = VELO_SUCCESS,
                     .keep_tests = true};
    velo_lang_front_stack_call(load_call, &c);
    return c.rc;
}

velo_error_code_t
velo_lang_load_tests(const char *path, const char *source, size_t len,
                     velo_lang_loaded_t *out, velo_lang_diag_list_t *diags,
                     velo_lang_eval_diag_t *diag)
{
    load_call_t c = {.path = path,
                     .source = source,
                     .len = len,
                     .out = out,
                     .diags = diags,
                     .diag = diag,
                     .rc = VELO_SUCCESS,
                     .tests = true};
    velo_lang_front_stack_call(load_call, &c);
    return c.rc;
}

/* The entry @p path is `stdlib:<module>.velo` (a census sweeping the standard
 * library loads each module by name)? Then it loads AS that module, under the
 * synthetic path "<module>" (owned; NULL when it is not one, the name is not
 * a standard module, a file of that very name exists, or on OOM), so a
 * standard module that imports an internal one, which imports it back, reads
 * one copy of it. A tool-facing form: a real file always wins. */
static char *
entry_as_stdlib(const char *path)
{
    if (strncmp(path, "stdlib:", 7) != 0) {
        return NULL;
    }
    const char *name = path + 7;
    size_t n = strlen(name);
    if (n <= 5 || strcmp(name + n - 5, ".velo") != 0) {
        return NULL;
    }
    n -= 5;
    if (velo_lang_stdlib_source(name, n) == NULL) {
        return NULL;
    }
    FILE *real = fopen(path, "rb");
    if (real != NULL) {
        fclose(real);
        return NULL;
    }
    return stdlib_path(name, n);
}

static velo_error_code_t
load_file_diags_untimed(const char *path, const char *extra_root,
                        const char *source, size_t len, bool tests,
                        bool keep_tests, velo_lang_loaded_t *out,
                        velo_lang_diag_list_t *diags,
                        velo_lang_eval_diag_t *diag)
{
    if (out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    out->merged = NULL;
    out->internal = NULL;
    /* A source with no path is an anonymous buffer: its imports resolve
     * against the working directory and its module path is NULL, "the file
     * being compiled", as for a program parsed without the loader. */
    const bool anonymous = path == NULL && source != NULL;
    if (path == NULL && !anonymous) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* A standard module's synthetic path always holds its embedded source:
     * the checker trusts a module by that path (tc_mod_is_stdlib). */
    if (source != NULL && path != NULL &&
        loader_stdlib_source_for_path(path) != NULL) {
        loader_diag_set(diag, VELO_ERROR_INVALID_ARGUMENT, 0, 0,
                        "a standard module's path cannot carry a supplied "
                        "source");
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (anonymous) {
        path = "";
    }

    load_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    ctx->diags = diags;
    ctx->tests = tests;
    ctx->keep_tests = keep_tests;
    ctx->entry_src = source;
    ctx->entry_len = len;
    size_t plen = strlen(path);
    char *entry = malloc(plen + 1);
    if (entry == NULL) {
        free(ctx);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    memcpy(entry, path, plen + 1);
    /* The search root: the entry's directory, separator included. */
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    /* Windows paths use '\\' (and accept '/'); split on whichever is last. */
    const char *bslash = strrchr(path, '\\');
    if (bslash != NULL && (slash == NULL || bslash > slash)) {
        slash = bslash;
    }
#endif
    size_t rlen = slash != NULL ? (size_t)(slash - path) + 1 : 0;
    ctx->root = malloc(rlen + 1);
    if (ctx->root == NULL) {
        free(entry);
        free(ctx);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    memcpy(ctx->root, path, rlen);
    ctx->root[rlen] = '\0';
    if (extra_root != NULL) {
        size_t elen = strlen(extra_root);
        /* With its separator, as @c root has: "dir" searches "dir/x.velo". */
        bool sep = elen > 0 && extra_root[elen - 1] != '/' &&
                   extra_root[elen - 1] != '\\';
        ctx->extra_root = malloc(elen + (sep ? 1 : 0) + 1);
        if (ctx->extra_root == NULL) {
            free(ctx->root);
            free(entry);
            free(ctx);
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        memcpy(ctx->extra_root, extra_root, elen);
        if (sep) {
            ctx->extra_root[elen++] = '/';
        }
        ctx->extra_root[elen] = '\0';
        /* The entry's own directory again searches nothing new. */
        if (strcmp(ctx->extra_root, ctx->root) == 0) {
            free(ctx->extra_root);
            ctx->extra_root = NULL;
        }
    }

    ctx->absent = calloc(1, sizeof *ctx->absent);
    if (ctx->absent == NULL) {
        free(ctx->root);
        free(ctx->extra_root);
        free(entry);
        free(ctx);
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    if (source == NULL) {
        char *std_entry = entry_as_stdlib(path);
        if (std_entry != NULL) {
            free(entry);
            entry = std_entry;
        }
    }
    velo_error_code_t rc = loader_load_one(ctx, entry, diag); /* frees entry */
    if (rc == VELO_SUCCESS) {
        rc = loader_load_prelude(ctx, diag);
    }
    if (rc == VELO_SUCCESS) {
        rc = merge_program(ctx, &out->merged, diag);
    }
    if (rc != VELO_SUCCESS) {
        out->internal = ctx;
        velo_lang_loaded_free(out);
        return rc;
    }
    if (anonymous) {
        ctx->mod_paths[0] = NULL;
    }
    out->internal = ctx;
    return VELO_SUCCESS;
}

void
velo_lang_loaded_free(velo_lang_loaded_t *out)
{
    if (out == NULL) {
        return;
    }
    /* The merged node is SHALLOW: its `items` array is owned but its elements
     * are borrowed from the per-file ASTs, and its `metas` array is borrowed
     * WHOLESALE from the main module's AST (merge_program). So: free the items
     * array and the node — never the metas array, and never velo_ast_free.
     *
     * Its EXPANSION POOLS are the exception, and must be freed by hand: the
     * checker runs on the MERGED node, so that is where the meta layer's
     * synthesized lexemes and orphaned subtrees accumulate, and nothing else
     * will reap them. */
    /* ORDER MATTERS. The per-file ASTs go FIRST, because a node the program
     * owns may still be sitting in one of their `items` lists — a generic task
     * that monomorphization moved into the pool, but did not unlink from the
     * file that declared it. Freeing the pool first would leave that file's
     * free walk READING `prog_owned` on a node that is already freed. So: let
     * each file's walk see its children (and skip the ones the pool owns), and
     * only then let the pool reap them. */
    load_ctx_t *ctx = out->internal;
    if (ctx != NULL) {
        for (size_t i = 0; i < ctx->count; i++) {
            velo_ast_free(ctx->files[i].ast);
        }
    }
    if (out->merged != NULL) {
        velo_ast_free_expansions(out->merged);
        /* Token lists the checker parsed into the merged program (a derived
         * body, typecheck_derive_json.c): after the pool, whose nodes borrow
         * their text. */
        for (size_t i = 0; i < out->merged->naux_tokens; i++) {
            velo_token_list_destroy(&out->merged->aux_tokens[i]);
        }
        free(out->merged->aux_tokens);
        free((void *)out->merged->items.items);
        /* The carried CHECKED actions: the array is the merged node's, its
         * elements each file's — the same split as `items`. */
        free((void *)out->merged->actions.items);
        free(out->merged);
        out->merged = NULL;
    }
    if (ctx != NULL) {
        for (size_t i = 0; i < ctx->count; i++) {
            /* The sources outlive every AST that borrows a slice of them — and
             * the pool's nodes borrow too, so this is the last thing to go. */
            velo_token_list_destroy(&ctx->files[i].toks);
            free(ctx->files[i].path);
            free(ctx->files[i].name);
            free(ctx->files[i].c_name);
        }
        for (size_t i = 0; i < ctx->nstrs; i++) {
            free(ctx->strs[i]);
        }
        free((void *)ctx->strs);
        if (ctx->absent != NULL) {
            for (size_t i = 0; i < ctx->absent->count; i++) {
                free(ctx->absent->paths[i]);
            }
            free((void *)ctx->absent->paths);
            free(ctx->absent->dirs);
            free(ctx->absent);
        }
        free(ctx->root);
        free(ctx->extra_root);
        free(ctx->files);
        free((void *)ctx->mod_paths);
        free(ctx);
        out->internal = NULL;
    }
}

const velo_token_list_t *
velo_lang_loaded_tokens(const velo_lang_loaded_t *loaded, uint16_t mod_id)
{
    const load_ctx_t *ctx = loaded != NULL ? loaded->internal : NULL;
    return ctx != NULL && mod_id < ctx->count ? &ctx->files[mod_id].toks : NULL;
}

size_t
velo_lang_loaded_absent_count(const velo_lang_loaded_t *loaded)
{
    const load_ctx_t *ctx = loaded != NULL ? loaded->internal : NULL;
    return ctx != NULL ? ctx->absent->count : 0;
}

bool
velo_lang_loaded_absent_complete(const velo_lang_loaded_t *loaded)
{
    const load_ctx_t *ctx = loaded != NULL ? loaded->internal : NULL;
    return ctx != NULL && !ctx->absent->lost;
}

const char *
velo_lang_loaded_absent(const velo_lang_loaded_t *loaded, size_t i,
                        bool *is_dir)
{
    const load_ctx_t *ctx = loaded != NULL ? loaded->internal : NULL;
    if (ctx == NULL || i >= ctx->absent->count) {
        return NULL;
    }
    if (is_dir != NULL) {
        *is_dir = ctx->absent->dirs[i];
    }
    return ctx->absent->paths[i];
}
