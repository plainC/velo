/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file loader_internal.h
 * @brief Private seam between the loader's translation units.
 *
 * loader.c (the import-graph walk, module resolution and the merge) and
 * loader_prelude.c (choosing, loading and importing the implicit prelude)
 * share the load state and the few helpers declared here.
 */
#ifndef VELO_LANG_LOADER_INTERNAL_H
#define VELO_LANG_LOADER_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"
#include "velo/lang/lexer.h" /* velo_token_list_t */
#include "velo/lang/loader.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_MODULE, VELO_PRELUDE_PATH */
#include "velo/lang/value.h"   /* velo_lang_eval_diag_t */
#include "velo/types.h"        /* velo_error_code_t */

/* The prelude's module name, and its synthetic path as resolve_module spells
 * a standard module. */
#define PRELUDE_NAME VELO_PRELUDE_MODULE
#define PRELUDE_PATH VELO_PRELUDE_PATH

/* One loaded source file. */
typedef struct {
    char *path;             /* resolved path (owned; dedup key) */
    velo_token_list_t toks; /* owned token stream (owns the source copy) */
    velo_ast_node_t *ast;   /* owned PROGRAM AST (borrows from toks) */
    /* The module's CANONICAL dotted name (`gpu.cuda`; owned), set by the
     * first import that resolves to this file; NULL for an entry nobody
     * imports. Every IMPORT naming the file points its @c text here, so all
     * of them spell the same module (docs/packages-design.md section 5). */
    char *name;
    /* Its C spelling (`gpu___P___cuda`; owned) when @c name is a package
     * path, else NULL; every IMPORT of the file carries it as @c c_path. */
    char *c_name;
    size_t c_name_len;
} loaded_file_t;

/* The probes of the module search that found nothing (path_kind,
 * root_holds): a path that appears later changes what an import resolves to. */
typedef struct {
    char **paths; /* owned */
    bool *dirs;   /* paths[i] was probed as a directory, else as a file */
    size_t count;
    size_t cap;
    bool lost; /* a probe could not be recorded (out of memory) */
} absent_set_t;

/* The loader's working state; also what velo_lang_loaded_t.internal points to.
 */
typedef struct {
    /* Heap-owned so a probe can note an absence through a const context. */
    absent_set_t *absent;
    loaded_file_t *files;
    size_t count;
    size_t cap;
    /* The merged program's `mod_paths` table: one borrowed pointer per file,
     * indexed by the mod_id stamped on that file's declarations. Owned here
     * (the strings stay owned by files[]), because velo_lang_loaded_t's
     * internals already outlive the merged program by contract. */
    const char **mod_paths;
    /* Where the module-level `@` attributes report (borrowed; may be NULL).
     * The loader is the only pass that sees the import graph — the merge keeps
     * each module's declarations, not the modules — so a `from <deprecated>
     * import …` warning can only be raised from here. What the attribute MEANS
     * still lives in the meta layer (velo/lang/meta.h), which supplies both the
     * validation and the wording. */
    velo_lang_diag_list_t *diags;
    /* The entry module's text when the caller supplies it (borrowed; NULL:
     * read the file). */
    const char *entry_src;
    size_t entry_len;
    /* The search root after the embedded stdlib: the ENTRY file's
     * directory, with its separator ("" for the working directory). Owned. */
    char *root;
    /* A second root, searched when @c root holds neither the module nor its
     * package (velo_lang_load_rooted: a query reading a module of a
     * package as its entry); NULL for none. Owned. */
    char *extra_root;
    /* Module paths synthesized by a `from <package> import <module>` rewrite,
     * borrowed by the rewritten IMPORT nodes until resolution re-points them
     * at the file record's name. Owned. */
    char **strs;
    size_t nstrs;
    /* `velo --test` (velo_lang_load_tests): keep every `@test` task, and let
     * the entry module (the runner the driver wrote) import `_test` modules
     * and private names. Only this and a query load (keep_tests) keep the
     * tests; every other load drops them as it reads. */
    bool tests;
    /* A compiler query (velo_lang_load_rooted): keep every `@test` task so a
     * call made only from a test is a site, without the runner's privileges. */
    bool keep_tests;
    /* The prelude's tokens, cut down to what the program reaches
     * (loader_load_prelude), for loader_load_one to take instead of the whole
     * module; NULL otherwise. */
    velo_token_list_t *prelude_toks;
    /* The canonical module path the import walk is about to load a file
     * under (borrowed; the importer's `want`), for that file's own imports
     * to name their importer by: loader_load_one takes and clears it. */
    const char *pending_name;
} load_ctx_t;

/** Fill @p diag (when non-NULL) with @p code at @p line:@p col. */
void loader_diag_set(velo_lang_eval_diag_t *diag, velo_error_code_t code,
                     uint32_t line, uint32_t col, const char *msg);

/** The embedded source for a synthetic standard-library path, or NULL. */
const char *loader_stdlib_source_for_path(const char *path);

/** Index of an already-loaded file by path, or -1. */
int loader_find_loaded(const load_ctx_t *ctx, const char *path);

/** True if @p ast declares a top-level name @p name (length @p n). */
bool loader_module_declares(const velo_ast_node_t *ast, const char *name,
                            size_t n);

/** Append @p child to @p list, growing it; false when out of memory. */
bool loader_list_append(velo_ast_list_t *list, velo_ast_node_t *child);

/**
 * Lex module @p path into @p toks: a standard module from its embedded
 * source (the prelude from its pre-lexed table), the entry from the supplied
 * text, anything else from the file. @p path stays the caller's.
 */
velo_error_code_t loader_read_module_tokens(load_ctx_t *ctx, const char *path,
                                            velo_token_list_t *toks,
                                            velo_lang_eval_diag_t *diag);

/** Load the file at @p path (taking ownership) and every module it imports. */
velo_error_code_t loader_load_one(load_ctx_t *ctx, char *path,
                                  velo_lang_eval_diag_t *diag);

/**
 * Load the prelude, or the part of it the program reaches (none at all when
 * it reaches nothing), and give every other module its implicit import.
 * Runs once the whole import graph is loaded.
 */
velo_error_code_t loader_load_prelude(load_ctx_t *ctx,
                                      velo_lang_eval_diag_t *diag);

#endif /* VELO_LANG_LOADER_INTERNAL_H */
