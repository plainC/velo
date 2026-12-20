/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* What a scanning query shares: the module set a caller names with --in, and
 * the sorted site list every answer prints. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h"
#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h"
#include "velo/lang/meta.h"
#include "velo/lang/stdlib.h"

#include "query_internal.h"

static char *
dup_text(const char *text)
{
    size_t n = strlen(text) + 1;
    char *p = malloc(n);
    if (p != NULL) {
        memcpy(p, text, n);
    }
    return p;
}

char *
q_module_key(const char *path)
{
    if (path[0] == '<') {
        return dup_text(path);
    }
#if defined(_WIN32)
    char *real = _fullpath(NULL, path, 0);
#else
    char *real = realpath(path, NULL);
#endif
    return real != NULL ? real : dup_text(path);
}

q_module_t *
q_modset_find(const q_modset_t *set, const char *key)
{
    for (size_t i = 0; i < set->n; i++) {
        if (strcmp(set->mods[i].key, key) == 0) {
            return &set->mods[i];
        }
    }
    return NULL;
}

void
q_modset_add(q_modset_t *set, const char *load, const char *show,
             const char *key, const char *source)
{
    if (q_modset_find(set, key) != NULL) {
        return;
    }
    if (set->n == set->cap) {
        size_t cap = set->cap != 0 ? set->cap * 2 : 64;
        q_module_t *grown = realloc(set->mods, cap * sizeof(*grown));
        if (grown == NULL) {
            set->oom = true;
            return;
        }
        set->mods = grown;
        set->cap = cap;
    }
    q_module_t m = {.load = dup_text(load),
                    .show = dup_text(show),
                    .key = dup_text(key),
                    .source = dup_text(source),
                    .root = set->walk_root != NULL ? dup_text(set->walk_root)
                                                   : NULL};
    if (m.load == NULL || m.show == NULL || m.key == NULL || m.source == NULL ||
        (set->walk_root != NULL && m.root == NULL)) {
        set->oom = true;
        free(m.load);
        free(m.show);
        free(m.key);
        free(m.source);
        free(m.root);
        return;
    }
    set->mods[set->n++] = m;
}

void
q_modset_free(q_modset_t *set)
{
    for (size_t i = 0; i < set->n; i++) {
        free(set->mods[i].load);
        free(set->mods[i].show);
        free(set->mods[i].key);
        free(set->mods[i].source);
        free(set->mods[i].root);
        q_str_free(&set->mods[i].err_msg);
        q_str_free(&set->mods[i].err_file);
    }
    free(set->mods);
    *set = (q_modset_t){0};
}

static int
module_cmp(const void *a, const void *b)
{
    const q_module_t *x = a;
    const q_module_t *y = b;
    int c = strcmp(x->show, y->show);
    return c != 0 ? c : strcmp(x->key, y->key);
}

void
q_modset_sort(q_modset_t *set)
{
    if (set->n != 0) {
        qsort(set->mods, set->n, sizeof(*set->mods), module_cmp);
    }
}

/* Is the line at @p p a `# @case` marker? */
static bool
is_case_line(const char *p)
{
    return strncmp(p, "# @case ", 8) == 0;
}

size_t
q_case_count(const char *source)
{
    size_t n = 0;
    for (const char *p = source; p != NULL && *p != '\0';) {
        n += is_case_line(p) ? 1 : 0;
        p = strchr(p, '\n');
        p = p != NULL ? p + 1 : NULL;
    }
    return n;
}

char *
q_case_program(const char *source, size_t index, size_t *len)
{
    const size_t total = strlen(source);
    char *out = malloc(total + 1);
    if (out == NULL) {
        return NULL;
    }
    size_t at = 0;
    size_t seen = 0;
    for (const char *p = source; *p != '\0';) {
        const char *eol = strchr(p, '\n');
        const size_t n = eol != NULL ? (size_t)(eol - p) : strlen(p);
        seen += is_case_line(p) ? 1 : 0;
        const bool keep = seen == index + 1 && !is_case_line(p);
        if (keep) {
            memcpy(out + at, p, n);
            at += n;
        }
        if (eol != NULL) {
            out[at++] = '\n';
        }
        p = eol != NULL ? eol + 1 : p + n;
    }
    out[at] = '\0';
    *len = at;
    return out;
}

static bool
is_velo_name(const char *name)
{
    size_t n = strlen(name);
    return n > 5 && strcmp(name + n - 5, ".velo") == 0;
}

/* The module path of a checkout's stdlib file @p path: below a
 * `lang/stdlib/` component, `/` as `.` and `.velo` dropped (`gpu/cuda.velo`
 * is `gpu.cuda`); else its basename's stem. Into @p out. */
static void
stdlib_name_of(const char *path, q_str_t *out)
{
    /* Separators as '/', so a Windows root spelling matches too; the LAST
     * `lang/stdlib/` names the stdlib directory. */
    q_str_t norm = {0};
    for (const char *c = path; *c != '\0'; c++) {
        char ch = *c;
        if (ch == '\\') {
            ch = '/';
        }
        q_str_put(&norm, &ch, 1);
    }
    const char *np = q_str_c(&norm);
    const char *at = NULL;
    for (const char *hit = strstr(np, "lang/stdlib/"); hit != NULL;
         hit = strstr(hit + 1, "lang/stdlib/")) {
        at = hit;
    }
    const char *rel =
        at != NULL ? at + strlen("lang/stdlib/") : q_path_base(np);
    size_t n = strlen(rel) - 5;
    for (size_t k = 0; k < n; k++) {
        char ch = rel[k];
        if (ch == '/') {
            ch = '.';
        }
        q_str_put(out, &ch, 1);
    }
    q_str_free(&norm);
}

static bool
is_stdlib_copy(const char *name, size_t n, const char *source)
{
    const char *embedded = velo_lang_stdlib_source(name, n);
    return embedded != NULL && strcmp(embedded, source) == 0;
}

/* A file of a set; a checkout's stdlib file is the embedded module. */
static void
add_file(q_modset_t *set, const char *path, const char *show)
{
    size_t len = 0;
    char *source = q_read_file(path, &len);
    if (source == NULL) {
        return; /* unreadable: not a module anyone can load */
    }
    const size_t before = set->n;
    q_str_t name = {0};
    stdlib_name_of(path, &name);
    if (is_stdlib_copy(q_str_c(&name), name.n, source)) {
        q_str_t key = {0};
        q_str_puts(&key, "<");
        q_str_puts(&key, q_str_c(&name));
        q_str_puts(&key, ">");
        q_modset_add(set, q_str_c(&name), q_str_c(&name), q_str_c(&key),
                     source);
        q_str_free(&key);
    } else {
        char *key = q_module_key(path);
        if (key != NULL) {
            q_modset_add(set, path, show, key, source);
        }
        free(key);
    }
    q_str_free(&name);
    set->nfiles += set->n - before;
    free(source);
}

/* A configured CMake tree holds generated and copied modules. */
static bool
is_build_tree(const char *dir)
{
    q_str_t probe = {0};
    q_str_puts(&probe, dir);
    q_str_puts(&probe, "/CMakeCache.txt");
    FILE *f = fopen(q_str_c(&probe), "rb");
    q_str_free(&probe);
    if (f != NULL) {
        fclose(f);
    }
    return f != NULL;
}

/* Walks @p dir, shown under @p show ("" or ending in `/`). A symlink is never
 * a directory here (velo_file_readdir_rooted), so the walk has no cycle. */
static bool
walk_dir(q_modset_t *set, const char *dir, const char *show)
{
    velo_dir_listing_t list;
    if (velo_file_readdir_rooted(dir, &list) != VELO_SUCCESS) {
        return false;
    }
    for (size_t i = 0; i < list.count; i++) {
        const velo_dir_entry_t *e = &list.entries[i];
        if (e->name[0] == '.' || (!e->is_dir && !is_velo_name(e->name))) {
            continue;
        }
        q_str_t path = {0};
        q_str_t shown = {0};
        q_str_puts(&path, dir);
        q_str_puts(&path, "/");
        q_str_puts(&path, e->name);
        q_str_puts(&shown, show);
        q_str_puts(&shown, e->name);
        if (!e->is_dir) {
            add_file(set, q_str_c(&path), q_str_c(&shown));
        } else if (!is_build_tree(q_str_c(&path))) {
            q_str_puts(&shown, "/");
            (void)walk_dir(set, q_str_c(&path), q_str_c(&shown));
        }
        q_str_free(&path);
        q_str_free(&shown);
    }
    velo_file_dir_listing_free(&list);
    return true;
}

/* What an absolute root prints instead of its path: nothing for the only root,
 * else its ordinal and name, which tell two roots of one name apart. */
static void
root_label(q_str_t *show, const char *path, size_t ordinal, bool dir)
{
    if (ordinal != 0) {
        char n[24];
        snprintf(n, sizeof n, "%zu:", ordinal);
        q_str_puts(show, n);
        q_str_puts(show, q_path_base(path));
        q_str_puts(show, dir ? "/" : "");
    } else if (!dir) {
        q_str_puts(show, q_path_base(path));
    }
}

/* One root. A relative root keeps its spelling in the answer, so a site feeds
 * back to --slice; an absolute one is stripped, so the bytes name no path of
 * this machine. */
static bool
add_root(q_modset_t *set, const char *root, size_t ordinal)
{
    size_t n = strlen(root);
    while (n > 1 && (root[n - 1] == '/' || root[n - 1] == '\\')) {
        n--;
    }
    q_str_t dir = {0};
    q_str_put(&dir, root, n);
    const char *path = q_str_c(&dir);
    bool ok = true;
    if (is_velo_name(path)) {
        FILE *f = fopen(path, "rb");
        ok = f != NULL;
        if (f != NULL) {
            fclose(f);
        }
        q_str_t show = {0};
        if (q_path_is_absolute(path)) {
            root_label(&show, path, ordinal, false);
        } else {
            q_str_puts(&show, path);
        }
        /* One file: its absolute package imports resolve from the working
         * directory, as `velo --outline pkg.mod` reads them. */
        set->walk_root = "";
        add_file(set, path, q_str_c(&show));
        set->walk_root = NULL;
        q_str_free(&show);
    } else {
        q_str_t show = {0};
        if (!q_path_is_absolute(path) && strcmp(path, ".") != 0) {
            q_str_puts(&show, path);
            q_str_puts(&show, "/");
        } else if (q_path_is_absolute(path)) {
            root_label(&show, path, ordinal, true);
        }
        /* A module found in a package under this root imports the package
         * absolutely, from here: the root is its extra search root. */
        set->walk_root = path;
        ok = walk_dir(set, path, q_str_c(&show));
        set->walk_root = NULL;
        q_str_free(&show);
    }
    q_str_free(&dir);
    return ok;
}

static void
add_stdlib(q_modset_t *set)
{
    set->stdlib = true;
    for (size_t i = 0; velo_lang_stdlib_name(i) != NULL; i++) {
        const char *name = velo_lang_stdlib_name(i);
        q_str_t key = {0};
        q_str_puts(&key, "<");
        q_str_puts(&key, name);
        q_str_puts(&key, ">");
        q_modset_add(set, name, name, q_str_c(&key),
                     velo_lang_stdlib_source(name, strlen(name)));
        q_str_free(&key);
    }
}

bool
q_modset_build(q_modset_t *set, const char *roots, bool stdlib,
               const char *flag, FILE *err)
{
    if (stdlib) {
        add_stdlib(set);
    }
    const char *p = roots != NULL ? roots : ".";
    const bool several = strchr(p, ',') != NULL;
    size_t ordinal = 0;
    for (const char *comma = p; comma != NULL;
         p = comma != NULL ? comma + 1 : p) {
        comma = strchr(p, ',');
        size_t n = comma != NULL ? (size_t)(comma - p) : strlen(p);
        q_str_t root = {0};
        q_str_put(&root, p, n);
        if (strcmp(q_str_c(&root), "stdlib") == 0) {
            add_stdlib(set);
        } else if (n != 0 &&
                   !add_root(set, q_str_c(&root), several ? ++ordinal : 0)) {
            fprintf(err, "velo: %s: no module or directory '%s'\n", flag,
                    q_str_c(&root));
            q_str_free(&root);
            return false;
        }
        q_str_free(&root);
    }
    /* Whichever order the roots came in, a stdlib twin is not a file then. */
    if (set->stdlib) {
        set->nfiles = 0;
        for (size_t i = 0; i < set->n; i++) {
            set->nfiles += set->mods[i].key[0] != '<' ? 1 : 0;
        }
    }
    return true;
}

/* --------------------------------------------------------------- sites --- */

q_site_t *
q_site_add(q_sites_t *sites, const char *file, uint32_t line, uint32_t col,
           const char *kind)
{
    if (sites->n == sites->cap) {
        size_t cap = sites->cap != 0 ? sites->cap * 2 : 32;
        q_site_t *grown = realloc(sites->p, cap * sizeof(*grown));
        if (grown == NULL) {
            sites->oom = true;
            return NULL;
        }
        sites->p = grown;
        sites->cap = cap;
    }
    q_site_t *s = &sites->p[sites->n++];
    *s = (q_site_t){.line = line, .col = col, .kind = kind};
    q_str_puts(&s->file, file);
    s->test = velo_ast_path_is_test_module(file, strlen(file));
    return s;
}

void
q_site_enclosing(q_site_t *site, const velo_ast_node_t *top,
                 const velo_ast_node_t *task)
{
    const char *name;
    uint32_t len;
    /* A rewrite's worker is its source task's body. */
    top = velo_ast_source_task(top);
    task = velo_ast_source_task(task);
    site->test =
        (top != NULL && velo_lang_meta_is_test(top)) ||
        (task != NULL && velo_lang_meta_is_test(task)) ||
        velo_ast_path_is_test_module(q_str_c(&site->file), site->file.n);
    if (top != NULL && top->static_of != NULL) {
        /* A static method runs as a top-level task: `P.make`. */
        q_source_name(top->static_of, &name, &len);
        q_str_put(&site->enclosing, name, len);
        q_str_puts(&site->enclosing, ".");
    }
    if (top != NULL && top->derived && top->static_of == NULL &&
        !top->mono_clone && top->src_name != NULL) {
        /* A minted task the source calls on its type: `Mode.of`. */
        q_str_put(&site->enclosing, top->src_name, top->src_name_len);
    } else if (top != NULL) {
        q_source_name(top, &name, &len);
        q_str_put(&site->enclosing, name, len);
    }
    if (task != NULL && task != top) {
        q_str_puts(&site->enclosing, ".");
        q_source_name(task, &name, &len);
        q_str_put(&site->enclosing, name, len);
    }
}

void
q_enclosing_at(const velo_ast_node_t *tree, uint32_t line, q_str_t *out)
{
    const velo_ast_node_t *best = NULL;
    for (size_t i = 0; tree != NULL && i < tree->items.count; i++) {
        const velo_ast_node_t *d = tree->items.items[i];
        if (d->kind != VELO_AST_IMPORT && d->text != NULL && d->line <= line &&
            (best == NULL || d->line >= best->line)) {
            best = d;
        }
    }
    if (best != NULL) {
        q_str_put(out, best->text, best->text_len);
    } else {
        q_str_puts(out, "-");
    }
}

static int
site_cmp(const void *a, const void *b)
{
    const q_site_t *x = a;
    const q_site_t *y = b;
    int c = strcmp(q_str_c(&x->file), q_str_c(&y->file));
    if (c == 0) {
        c = (x->line > y->line) - (x->line < y->line);
    }
    if (c == 0) {
        c = (x->col > y->col) - (x->col < y->col);
    }
    return c != 0 ? c : strcmp(x->kind, y->kind);
}

void
q_sites_finish(q_sites_t *sites)
{
    if (sites->n == 0) {
        return;
    }
    qsort(sites->p, sites->n, sizeof(*sites->p), site_cmp);
    size_t keep = 1;
    for (size_t i = 1; i < sites->n; i++) {
        if (site_cmp(&sites->p[keep - 1], &sites->p[i]) == 0) {
            q_str_free(&sites->p[i].file);
            q_str_free(&sites->p[i].enclosing);
            q_str_free(&sites->p[i].note);
        } else {
            sites->p[keep++] = sites->p[i];
        }
    }
    sites->n = keep;
}

void
q_sites_free(q_sites_t *sites)
{
    for (size_t i = 0; i < sites->n; i++) {
        q_str_free(&sites->p[i].file);
        q_str_free(&sites->p[i].enclosing);
        q_str_free(&sites->p[i].note);
    }
    free(sites->p);
    *sites = (q_sites_t){0};
}

/** The sites of one file, from @p i: a run, since they are sorted by file. */
static size_t
module_run(const q_sites_t *sites, size_t i, size_t *unresolved)
{
    const char *file = q_str_c(&sites->p[i].file);
    size_t end = i;
    *unresolved = 0;
    for (; end < sites->n; end++) {
        if (strcmp(q_str_c(&sites->p[end].file), file) != 0) {
            break;
        }
        if (strncmp(sites->p[end].kind, "unresolved:", 11) == 0) {
            (*unresolved)++;
        }
    }
    return end - i;
}

/** How many modules hold a site. */
static size_t
module_rows(const q_sites_t *sites)
{
    size_t rows = 0;
    size_t unresolved = 0;
    for (size_t i = 0; i < sites->n; i += module_run(sites, i, &unresolved)) {
        rows++;
    }
    return rows;
}

/** @p rows cut to @p opts' limit. */
static size_t
rows_shown(size_t rows, const velo_query_scan_opts_t *opts)
{
    return opts->limit >= 0 && (size_t)opts->limit < rows ? (size_t)opts->limit
                                                          : rows;
}

static void
modules_json(const q_sites_t *sites, size_t shown, FILE *out)
{
    fputs("\"modules\":[", out);
    size_t i = 0;
    for (size_t row = 0; row < shown; row++) {
        size_t unresolved = 0;
        const size_t n = module_run(sites, i, &unresolved);
        const q_str_t *file = &sites->p[i].file;
        fputs(row != 0 ? ",{\"file\":" : "{\"file\":", out);
        q_json_str(out, q_str_c(file), file->n);
        fprintf(out, ",\"sites\":%zu,\"unresolved\":%zu}", n, unresolved);
        i += n;
    }
    fputc(']', out);
}

void
q_sites_json(const q_sites_t *sites, const velo_query_scan_opts_t *opts,
             FILE *out)
{
    fprintf(out, "\"total\":%zu,", sites->n);
    if (opts->count) {
        const size_t rows = module_rows(sites);
        fprintf(out, "\"total_modules\":%zu,", rows);
        modules_json(sites, rows_shown(rows, opts), out);
        return;
    }
    const size_t shown = rows_shown(sites->n, opts);
    fputs("\"sites\":[", out);
    for (size_t i = 0; i < shown; i++) {
        const q_site_t *s = &sites->p[i];
        fputs(i != 0 ? ",{\"file\":" : "{\"file\":", out);
        q_json_str(out, q_str_c(&s->file), s->file.n);
        fprintf(out, ",\"line\":%u,\"col\":%u,\"enclosing\":", s->line, s->col);
        q_json_str(out, q_str_c(&s->enclosing), s->enclosing.n);
        fputs(",\"kind\":", out);
        q_json_str(out, s->kind, strlen(s->kind));
        if (s->test) {
            fputs(",\"test\":true", out);
        }
        if (s->note.n != 0) {
            fputs(",\"source\":", out);
            q_json_str(out, q_str_c(&s->note), s->note.n);
        }
        fputc('}', out);
    }
    fputc(']', out);
}

void
q_sites_text(const q_sites_t *sites, const velo_query_scan_opts_t *opts,
             FILE *out)
{
    if (opts->count) {
        const size_t rows = module_rows(sites);
        const size_t shown = rows_shown(rows, opts);
        size_t i = 0;
        for (size_t row = 0; row < shown; row++) {
            size_t unresolved = 0;
            const size_t n = module_run(sites, i, &unresolved);
            fprintf(out, "%s %zu", q_str_c(&sites->p[i].file), n);
            if (unresolved != 0) {
                fprintf(out, " (%zu unresolved)", unresolved);
            }
            fputc('\n', out);
            i += n;
        }
        if (shown < rows) {
            fprintf(out, "... %zu more module%s\n", rows - shown,
                    rows - shown == 1 ? "" : "s");
        }
        return;
    }
    const size_t shown = rows_shown(sites->n, opts);
    for (size_t i = 0; i < shown; i++) {
        const q_site_t *s = &sites->p[i];
        fprintf(out, "%s:%u:%u %s %s%s%s%s\n", q_str_c(&s->file), s->line,
                s->col, q_str_c(&s->enclosing), s->kind,
                s->test ? " (test)" : "", s->note.n != 0 ? " | " : "",
                q_str_c(&s->note));
    }
    if (shown < sites->n) {
        fprintf(out, "... %zu more site%s\n", sites->n - shown,
                sites->n - shown == 1 ? "" : "s");
    }
}
