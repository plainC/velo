/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file loader.h
 * @brief Multi-file loader for domain.velo: resolve `from X import …`, load
 * each file once, and merge them into one program.
 *
 * `velo prog.velo` may pull in other modules with `from util import helper`
 * (Python-style; `util` names the file `util.velo`, resolved against the
 * importing file's directory). The loader reads + parses each file exactly once
 * (deduped by resolved path; import cycles terminate), enforces the mandatory
 * module docstring per file, validates the named imports exist, and merges
 * every module's declarations into a single @ref VELO_AST_PROGRAM — so
 * cross-module calls resolve in one function table and each task still inherits
 * ITS module's provenance tags. The merged program feeds the normal
 * check/compile/run path. See docs/lang/README.md.
 */
#ifndef VELO_LANG_LOADER_H
#define VELO_LANG_LOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"  /* velo_lang_diag_list_t */
#include "velo/lang/lexer.h" /* velo_token_list_t */
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */
#include "velo/types.h"      /* velo_error_code_t */

/**
 * @brief A loaded, merged multi-file program.
 *
 * @c merged is a @ref VELO_AST_PROGRAM whose @c items borrow the declaration
 * nodes owned by the per-file ASTs held in @c internal — so @c internal (and
 * thus every file's source) must outlive both @c merged AND any compiled
 * program built from it. Release with @ref velo_lang_loaded_free, AFTER freeing
 * any such @ref velo_lang_program_t.
 */
typedef struct velo_lang_loaded {
    velo_ast_node_t *merged; /**< Merged program (items borrow the files'). */
    void *internal;          /**< Owned per-file token lists + ASTs + paths. */
} velo_lang_loaded_t;

/**
 * @brief Loads @p path and its transitive `from … import` dependencies, merging
 *        them into @p out->merged.
 *
 * Each file is read + parsed once (deduped by resolved path; cycles terminate).
 * Relative imports resolve against the importing file's directory. Every file
 * must open with a module docstring, and each imported name must exist in its
 * module, else a @ref VELO_ERROR_LANG_* is returned with detail in @p diag.
 *
 * @param path The entry `.velo` file (becomes the program's main module).
 * @param out  Filled on success (release with @ref velo_lang_loaded_free).
 * @param diag Receives error detail on failure; may be NULL.
 */
velo_error_code_t velo_lang_load_file(const char *path, velo_lang_loaded_t *out,
                                      velo_lang_eval_diag_t *diag);

/**
 * @brief @ref velo_lang_load_file, collecting the load's diagnostics into
 *        @p diags (optional).
 *
 * The loader is the only pass that sees the import graph — the merge keeps each
 * module's declarations, not the modules — so the diagnostics that are ABOUT a
 * module can only be raised here: today, importing a `@deprecated` module
 * warns, once per `from … import`. Everything else a module's `@` attributes
 * mean lives in velo/lang/meta.h; this entry just supplies the site.
 *
 * @p diags collects the load's **errors** as well, each with the file it is in
 * (@c velo_lang_diag_t::path) — a merged program spans several sources, and a
 * bare line:col would be read against the entry file. @p diag still receives
 * the error too, but with the file composed into its message text, because
 * @ref velo_lang_eval_diag_t has nowhere else to put it.
 *
 * SO: a caller that passes BOTH must report from @p diags and fall back to
 * @p diag only when the list does not carry the error (@ref
 * velo_lang_diag_has_error) — printing both would name the file twice, which is
 * the very thing @c path exists to avoid. (An out-of-memory failure is the one
 * error that reaches @p diag alone: recording it would allocate.)
 */
velo_error_code_t velo_lang_load_file_diags(const char *path,
                                            velo_lang_loaded_t *out,
                                            velo_lang_diag_list_t *diags,
                                            velo_lang_eval_diag_t *diag);

/**
 * @brief @ref velo_lang_load_file_diags with the entry module's text given:
 *        @p source (@p len bytes, borrowed for the call) stands for the file at
 *        @p path, which still names the module and the directory its imports
 *        resolve against. Imported modules are read as usual. A NULL @p path
 *        loads an anonymous buffer: imports resolve against the working
 *        directory and the entry module has no path (its `mod_paths` row is
 *        NULL).
 */
velo_error_code_t velo_lang_load_source_diags(const char *path,
                                              const char *source, size_t len,
                                              velo_lang_loaded_t *out,
                                              velo_lang_diag_list_t *diags,
                                              velo_lang_eval_diag_t *diag);

/**
 * @brief @ref velo_lang_load_source_diags for `velo --test`: keeps every
 *        `@test` task (every other load drops them as it reads a module),
 *        and lets the entry module, the runner the driver wrote, import
 *        `_test` modules and name private declarations. The merged program
 *        has @c test_runner set.
 */
velo_error_code_t velo_lang_load_tests(const char *path, const char *source,
                                       size_t len, velo_lang_loaded_t *out,
                                       velo_lang_diag_list_t *diags,
                                       velo_lang_eval_diag_t *diag);

/** A standard module that MOVED: an import of its old name resolves to the
 *  new one and warns, until the release that removes the row. */
typedef struct {
    const char *old_name;
    const char *new_name;
    const char *removed_in;
} velo_lang_module_rename_t;

/** The rename row whose old name is @p name (@p len bytes), or NULL. The loader
 *  applies it to an import, the compiler queries to a module spec. */
const velo_lang_module_rename_t *velo_lang_module_rename_find(const char *name,
                                                              size_t len);

/**
 * @brief @ref velo_lang_load_source_diags (or, with a NULL @p source, @ref
 *        velo_lang_load_file_diags) with a SECOND search root, @p
 *        extra_root: a module path the entry's directory holds neither as a
 *        file nor as a package is looked up under it (docs/packages-design.md
 *        section 8). For a tool that reads a module of a package as its
 *        entry (`velo --outline gpu.util`, a corpus scan): its absolute
 *        imports name the package from the root above it. NULL: no extra
 *        root, exactly the two calls above. It KEEPS every `@test` task (no
 *        runner privileges, unlike @ref velo_lang_load_tests), so a query
 *        sees the sites inside tests.
 */
velo_error_code_t velo_lang_load_rooted(const char *path,
                                        const char *extra_root,
                                        const char *source, size_t len,
                                        velo_lang_loaded_t *out,
                                        velo_lang_diag_list_t *diags,
                                        velo_lang_eval_diag_t *diag);

/** @brief Releases a loaded program (its files' ASTs, token lists, and the
 *  shallow merged node). NULL-safe. Free any compiled program FIRST. */
void velo_lang_loaded_free(velo_lang_loaded_t *out);

/**
 * @brief The token stream of module @p mod_id (a declaration's @c mod_id), or
 *        NULL when there is no such module. Owned by @p loaded.
 */
const velo_token_list_t *
velo_lang_loaded_tokens(const velo_lang_loaded_t *loaded, uint16_t mod_id);

/**
 * @brief How many module-search probes of the load found nothing (see
 *        @ref velo_lang_loaded_absent).
 */
size_t velo_lang_loaded_absent_count(const velo_lang_loaded_t *loaded);

/** @brief False when a probe could not be recorded (out of memory): the
 *  list is then incomplete and a cache of the load must not be kept. */
bool velo_lang_loaded_absent_complete(const velo_lang_loaded_t *loaded);

/**
 * @brief The @p i-th path the module search looked for and did not find, as
 *        the loader opened it (relative to the working directory); @p
 *        is_dir tells whether it was probed as a package directory or a
 *        module file. NULL when @p i is out of range. Owned by @p loaded.
 *        A path that exists later changes what an import resolves to, so a
 *        cache of the load re-probes each (the daemon's program cache).
 */
const char *velo_lang_loaded_absent(const velo_lang_loaded_t *loaded, size_t i,
                                    bool *is_dir);

#endif /* VELO_LANG_LOADER_H */
