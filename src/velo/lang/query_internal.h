/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file query_internal.h
 * @brief The seam the query family shares: a session over one module, the
 *        declaration list, the one signature printer and the JSON spelling.
 *
 * A session holds TWO trees. @c tree is a private recovering parse, in source
 * order and never checked, so a query answers for a broken module. The checked
 * tree (@c loaded) exists only when the module loads and checks; the checker
 * rewrites it (generics become clones, macros expand), so it is read for what
 * only the checker knows. A later query (`--ast`, `--match`) adds a file here
 * and reads the same session.
 */
#ifndef VELO_LANG_QUERY_INTERNAL_H
#define VELO_LANG_QUERY_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/query.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck.h"

/** A growable string. Allocation failure latches @c oom; every append is then
 *  a no-op and the driver refuses at the end. */
typedef struct {
    char *p;
    size_t n;
    size_t cap;
    bool oom;
} q_str_t;

void q_str_put(q_str_t *s, const char *text, size_t n);
void q_str_puts(q_str_t *s, const char *text);
void q_str_free(q_str_t *s);
/** @p s as a NUL-terminated string, never NULL. */
const char *q_str_c(const q_str_t *s);

/** Appends the rest of @p f. False on a read error or OOM. */
bool q_str_read(q_str_t *s, FILE *f);

/** One line of an outline; also what --slice and --facts look a name up in. */
typedef struct {
    const char *kind;  /**< "task", "method", "field", "struct", ... */
    const char *name;  /**< Borrowed; not NUL-terminated. */
    uint32_t name_len; /**< Length of @c name. */
    const char *owner; /**< The struct or enum holding it, or NULL. */
    uint32_t owner_len;
    uint32_t line;       /**< Source line; generated: the owner's line. */
    uint32_t first_line; /**< Its first attribute's line, or @c line. */
    uint32_t
        group_line; /**< The top-level declaration's line (the sort key). */
    q_str_t signature;
    q_str_t decorators; /**< One attribute a line, "" when none. */
    const char *doc;    /**< The raw docstring lexeme, or NULL. */
    uint32_t doc_len;   /**< Length of @c doc. */
    bool generated;     /**< No source: a macro or @derive made it. */
    bool inferred;      /**< The signature's `-> T` is the checker's. */
    bool unparsed;      /**< Its declaration does not parse. */
} q_item_t;

/** A session over one module. */
typedef struct {
    char *path;   /**< The loader's path: a file, or "<name>" for stdlib. */
    char *module; /**< Display name: the stem, or the stdlib name. */
    char *dir;    /**< @c path's directory as given, stripped from messages. */
    /** A second search root for its imports (velo_lang_load_rooted), owned;
     *  NULL for none. Set for a package module read as the entry: `pkg.mod`
     *  under the working directory, or a module a scan found under its root,
     *  so its absolute `pkg.x` imports resolve from that root. */
    char *extra_root;
    /** The rename row the bound module name went through (`cuda` for
     *  `gpu.cuda`), or NULL: the query says so on stderr. */
    const velo_lang_module_rename_t *renamed;

    velo_token_list_t toks;
    bool have_toks;
    velo_ast_node_t *tree; /**< The recovering parse, or NULL. */

    bool scanning; /**< A scanning query: what a name means is all it asks. */
    bool unparsed; /**< Some of the module does not parse or lex. */
    bool broken;   /**< The module has an error; the fields below name it. */
    uint32_t err_line;
    uint32_t err_col;
    q_str_t err_msg;
    q_str_t err_file; /**< The imported module at fault; empty for this one. */

    char *entry_src; /**< A `# @case` program's text, in place of the file. */
    size_t entry_len;

    /** `--from`: the importer whose program @c loaded is, the module a
     *  declaration of this one is judged in; NULL: this module is the entry.
     *  The importer's loader path, its display name and its search root
     *  (velo_lang_load_rooted's), each owned. */
    char *from_path;
    char *from_module;
    char *from_root;
    /** This module's @c mod_id in @c loaded: 0 unless @c from_path is set. */
    uint16_t mod_id;
    /** @c from_path loaded, and its graph does not hold this module. */
    bool not_imported;

    velo_lang_loaded_t loaded;
    bool have_loaded;
    velo_lang_typeinfo_t *types; /**< Non-NULL exactly while checked. */

    q_item_t *items; /**< The declarations, sorted. */
    size_t nitems;
    size_t items_cap;
} q_session_t;

/** JSON string field @p key of one decline record (@p n bytes), decoded into
 *  @p out. False when the record has none. */
bool q_record_str(const char *rec, size_t n, const char *key, q_str_t *out);

/** Numeric field @p pat (`"key":`) of one decline record, or 0. */
uint32_t q_record_num(const char *rec, size_t n, const char *pat);

/** What the C backend did with one declaration. */
typedef enum {
    Q_NATIVE_LOWERED,   /**< the program lowered: so did the declaration */
    Q_NATIVE_DECLINED,  /**< it did not, and records name the declaration */
    Q_NATIVE_UNDECIDED, /**< it did not, and no record names the declaration */
} q_native_t;

/** The one rule behind `--facts`' `native:` and `@facts[native=]`: @p decl's
 *  verdict from the decline @p records of a run that @p lowered or not. A
 *  program that lowered answers LOWERED whatever the records say (a shape the
 *  backend refused and then lowered another way leaves records behind). For
 *  DECLINED, @p rows gets `<message> (<gate>)` per record, `; `-joined.
 *  @p first, @p last and @p generated are record_is_decl's span: the lines of
 *  @p decl's declaration, and whether a macro or derive made it. */
q_native_t q_native_of(const char *records, bool lowered,
                       const velo_ast_node_t *decl, uint32_t first,
                       uint32_t last, bool generated, q_str_t *rows);

/** A declaration in the checked tree with the struct or enum holding it. */
typedef struct {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner;
} q_decl_t;

/** Sizing @ref q_find_checked's result: a generic's instantiations. */
#define Q_MAX_INSTANCES 64

/** The declaration(s) @p item names in the checked tree: one, or a generic's
 *  clones, sorted by name. @return how many, at most @p max. */
size_t q_find_checked(const q_session_t *s, const q_item_t *item, q_decl_t *out,
                      size_t max);

/** Does the merged @p program's entry module (mod_id 0) declare `main`? */
bool q_entry_has_main(const velo_ast_node_t *program);

/** The last component of @p path, either separator. */
const char *q_path_base(const char *path);
/** Is @p p an absolute path, either platform's? */
bool q_path_is_absolute(const char *p);

/** The first token of the declaration on source line @p line. */
size_t q_decl_token(const velo_token_list_t *toks, uint32_t line);

/** THE signature printer: the header of the declaration at token @p i as
 *  written (a multi-line header folded onto one line), appended to @p out. */
void q_signature(const velo_token_list_t *toks, size_t i, q_str_t *out);
/* Token @p i of @p toks spells a name: an identifier, or `error` after `.`,
 * `task` or `def` (the parser's expect_name positions). */
bool q_spells_a_name(const velo_token_t *toks, size_t i);

/** The line the declaration at token @p i ends on, multi-line strings
 *  included. */
uint32_t q_decl_end_line(const velo_token_list_t *toks, size_t i);

/** The signature of a declaration with no source (a generated one), from the
 *  checker's types. Needs a live check. */
void q_signature_of_ast(const velo_ast_node_t *decl, q_str_t *out);

/** Did the checker's expansion passes make @p decl (it has no source)? */
bool q_is_generated(const velo_ast_node_t *decl);

/** Is @p decl the task the checker hoisted the `@staticmethod` @p name of the
 *  struct @p owner into? */
bool q_is_static_method_of(const velo_ast_node_t *decl, const char *owner,
                           uint32_t owner_len, const char *name,
                           uint32_t name_len);

/** @p decl's name in the source: the template's for a clone, a static
 *  method's own (its struct is @c static_of). */
void q_source_name(const velo_ast_node_t *decl, const char **name,
                   uint32_t *len);

/** The display name of module @p mod_id: an imported module's canonical name
 *  (`gpu.cuda`), the entry's @p main_name when given, else a path's stem. */
void q_module_name(const velo_ast_node_t *program, uint16_t mod_id,
                   const char *main_name, q_str_t *out);

/** @p text as a JSON string, quotes included. */
void q_json_str(FILE *out, const char *text, size_t n);
/** The session's `"module":…` and `"errors":[…]` members, each with a comma
 *  after. */
void q_json_header(const q_session_t *s, FILE *out);
/** The text answer's header: the module line and the first error, if any. */
void q_text_header(const q_session_t *s, FILE *out);
/** The first error's line of a text answer, if any. */
void q_text_error(const q_session_t *s, FILE *out);

/** Binds and parses the module @p module, and checks it when @p check. No
 *  declaration list. False when there is no such module or memory ran out. */
bool q_session_open(q_session_t *s, const char *module, bool check);

/** Sets @p s's extra search root (copied; NULL clears) BEFORE it opens: the
 *  scan root a corpus module was found under. False on OOM. */
bool q_session_set_root(q_session_t *s, const char *root);
/** @ref q_session_open on the @p index'th program of the `# @case` file
 *  @p module: its text with every other line blanked, so a line is the
 *  file's own. */
bool q_session_open_case(q_session_t *s, const char *module, bool check,
                         size_t index);
void q_session_free(q_session_t *s);
/** How many `# @case` programs @p source holds; 0 for an ordinary module. */
size_t q_case_count(const char *source);
/** The @p index'th program of @p source: its `# @case` line and block, every
 *  other line empty. Caller frees. */
char *q_case_program(const char *source, size_t index, size_t *len);
/** The whole of @p path, NUL-terminated, or NULL. */
char *q_read_file(const char *path, size_t *len);

/** The kinds of a site the checker did not resolve. */
#define Q_UNRESOLVED_BROKEN "unresolved:module-has-errors"
#define Q_UNRESOLVED_CASES "unresolved:multi-program-file"

/** One module a scanning query reads. */
typedef struct {
    char *load;       /**< What the session binds: a path or a stdlib name. */
    char *show;       /**< What the answer prints, never an absolute path. */
    char *key;        /**< Its identity across programs. */
    char *source;     /**< Its text, for the name filter. */
    char *root;       /**< The scan root it was found under; NULL: none. */
    bool picked;      /**< Passed the name filter. */
    bool covered;     /**< Some program that checks included it. */
    bool blamed;      /**< Its error left a mention unresolved. */
    q_str_t err_msg;  /**< Its first error, when it does not check. */
    q_str_t err_file; /**< The module at fault, shown. */
    uint32_t err_line;
    uint32_t err_col;
} q_module_t;

/** The module set of a scanning query, sorted by @c show. */
typedef struct {
    q_module_t *mods;
    size_t n;
    size_t cap;
    size_t nfiles;         /**< How many are files, not stdlib. */
    const char *walk_root; /**< The root being added, borrowed while
                                q_modset_build adds it; NULL otherwise. */
    bool stdlib;           /**< The standard library is in the set. */
    bool oom;
} q_modset_t;

/** Fills @p set from the comma-separated @p roots (NULL: the current
 *  directory). A directory is walked for `*.velo`, past hidden directories and
 *  build trees. @return false, with one line on @p err, for a root that does
 *  not exist. */
bool q_modset_build(q_modset_t *set, const char *roots, bool stdlib,
                    const char *flag, FILE *err);
/** Adds the module @p load keyed @p key, shown as @p show, unless present. */
void q_modset_add(q_modset_t *set, const char *load, const char *show,
                  const char *key, const char *source);
void q_modset_sort(q_modset_t *set);
void q_modset_free(q_modset_t *set);
/** The module whose identity is @p key, or NULL. */
q_module_t *q_modset_find(const q_modset_t *set, const char *key);
/** The identity of the module at the loader's @p path. Caller frees. */
char *q_module_key(const char *path);

typedef struct q_stamp_walk q_stamp_walk_t;

/** Told each stamped name of a checked declaration: @p decl, a member of
 *  @p owner when that is not NULL, named at @p at. @p kind is a site kind. */
typedef void (*q_stamp_fn)(void *ctx, const q_stamp_walk_t *w,
                           const velo_ast_node_t *at,
                           const velo_ast_node_t *decl,
                           const velo_ast_node_t *owner, const char *kind);

/** The walk of @ref q_stamps_walk. */
struct q_stamp_walk {
    q_stamp_fn fn;
    void *ctx;
    const velo_ast_node_t *task; /**< The task or method being walked. */
    bool oom;
};

/** Visits every stamped name under the checked @p decl. False on OOM. */
bool q_stamps_walk(const velo_ast_node_t *decl, q_stamp_fn fn, void *ctx);

/** One site of an answer. */
typedef struct {
    q_str_t file;
    uint32_t line;
    uint32_t col;
    q_str_t enclosing; /**< The declaration holding it, for --slice. */
    q_str_t note;      /**< The source line, for --match; else empty. */
    const char *kind;  /**< Static. */
    bool test;         /**< In a `@test` task or a `_test` module. */
} q_site_t;

/** A growable site list. */
typedef struct {
    q_site_t *p;
    size_t n;
    size_t cap;
    bool oom;
} q_sites_t;

/** Appends a site with no enclosing declaration yet. NULL when memory ran out.
 *  Its strings are the list's. */
q_site_t *q_site_add(q_sites_t *sites, const char *file, uint32_t line,
                     uint32_t col, const char *kind);
/** Sets @p site's enclosing to the source spelling of @p top and @p task. */
void q_site_enclosing(q_site_t *site, const velo_ast_node_t *top,
                      const velo_ast_node_t *task);
/** Sorts by file, line, column, kind and drops repeats: a generic's clones
 *  report one source site once. */
void q_sites_finish(q_sites_t *sites);
void q_sites_free(q_sites_t *sites);
/** The name of the top-level declaration on or before @p line of @p tree. */
void q_enclosing_at(const velo_ast_node_t *tree, uint32_t line, q_str_t *out);

/** The answer as JSON: `"total":N` and `"sites":[…]`, or with @c count
 *  `"modules":[…]`, cut to @c limit rows. */
void q_sites_json(const q_sites_t *sites, const velo_query_scan_opts_t *opts,
                  FILE *out);
/** The answer's rows: one `<file>:<line>:<col> <enclosing> <kind>` a line, or
 *  with @c count one `<file> <sites>` a line. A row @c limit cut says how many
 *  are left. */
void q_sites_text(const q_sites_t *sites, const velo_query_scan_opts_t *opts,
                  FILE *out);

/** A scanned module's first error becomes @p s's, unless it has its own. */
void q_session_blame(q_session_t *s, const q_module_t *from);

/** The printers. Each returns a VELO_QUERY_EXIT_ status. */
int q_print_outline(q_session_t *s, bool json, FILE *out);
int q_print_slice(q_session_t *s, const q_item_t *item, bool json, FILE *out);
int q_print_facts(q_session_t *s, const q_item_t *item, bool json, FILE *out,
                  FILE *err);
int q_print_uses(q_session_t *s, const q_item_t *item, bool callers,
                 const velo_query_scan_opts_t *opts, FILE *out, FILE *err);
int q_print_match(const char *pattern, const velo_query_scan_opts_t *opts,
                  FILE *out, FILE *err);

#endif /* VELO_LANG_QUERY_INTERNAL_H */
