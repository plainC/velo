/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file query.h
 * @brief Read-only compiler queries: `--outline`, `--slice`, `--facts`,
 *        `--uses`, `--callers`, `--match`.
 *
 * Each answers one question about a module so a reader need not open the
 * file. Output names no absolute path and depends on nothing but the module's
 * source, so a query can be diffed and cached. A query runs nothing from the
 * program; `@` compile-time evaluation behaves as in a check. Facts come from
 * the plans, the classifier and the gates through their existing reports; a
 * query restates no rule. See docs/compiler-queries.md.
 */
#ifndef VELO_LANG_QUERY_H
#define VELO_LANG_QUERY_H

#include <stdbool.h>
#include <stdio.h>

/** The query family. */
typedef enum velo_query_kind {
    VELO_QUERY_OUTLINE, /**< Declarations with no bodies. */
    VELO_QUERY_SLICE,   /**< One declaration and the signatures it uses. */
    VELO_QUERY_FACTS,   /**< What the compiler knows about one task. */
    VELO_QUERY_USES,    /**< Every site that names one declaration. */
    VELO_QUERY_CALLERS, /**< Every site that calls one declaration. */
    VELO_QUERY_MATCH,   /**< Every site a structural pattern matches. */
} velo_query_kind_t;

/** Exit status: answered, the module parses and checks. */
#define VELO_QUERY_EXIT_OK 0
/** Exit status: no answer (no such module or name); one line on the err
 *  stream. */
#define VELO_QUERY_EXIT_REFUSED 1
/** Exit status: answered as far as the module's errors allow; the answer
 *  carries the first error. */
#define VELO_QUERY_EXIT_BROKEN 3

/**
 * @brief Answers one query.
 *
 * @param kind Which query.
 * @param spec `<module>` for an outline; `<module>.<name>` or
 *             `<module>.<Struct>.<name>` otherwise. A module is a `.velo`
 *             path or a standard-library name.
 * @param json Print one JSON object rather than text.
 * @param from For VELO_QUERY_FACTS, a module that imports @p spec's (as a
 *             module is named in @p spec), or NULL: the declaration is judged
 *             in that importer's merged program, not its own module's alone.
 *             Ignored by the other queries.
 * @param out  Receives the answer.
 * @param err  Receives a refusal.
 * @return One of the VELO_QUERY_EXIT_ statuses.
 */
int velo_lang_query_run(velo_query_kind_t kind, const char *spec, bool json,
                        const char *from, FILE *out, FILE *err);

/** How a scanning query prints its answer. */
typedef struct velo_query_scan_opts {
    const char *roots; /**< Comma-separated files and directories to scan, or
                            NULL for the current directory. */
    bool json;         /**< One JSON object rather than text. */
    bool count;        /**< A row per module, not per site. */
    int limit;         /**< The most rows printed; negative for all. The total
                            is always reported. */
} velo_query_scan_opts_t;

/**
 * @brief Answers a query over a set of modules.
 *
 * @param kind VELO_QUERY_USES, VELO_QUERY_CALLERS or VELO_QUERY_MATCH.
 * @param spec `<module>.<name>` or `<module>.<Struct>.<name>`; for a match,
 *             the pattern.
 * @param opts The roots and the shape of the answer.
 * @param out  Receives the answer.
 * @param err  Receives a refusal.
 * @return One of the VELO_QUERY_EXIT_ statuses.
 */
int velo_lang_query_scan(velo_query_kind_t kind, const char *spec,
                         const velo_query_scan_opts_t *opts, FILE *out,
                         FILE *err);

#endif /* VELO_LANG_QUERY_H */
