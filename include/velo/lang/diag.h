/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file diag.h
 * @brief domain.velo compile-time diagnostics: severities, a diagnostic list,
 *        the promotion policy, and the one renderer.
 *
 * A compile-time report has three severities:
 *
 *   - @ref VELO_LANG_SEVERITY_ERROR   — the program is rejected.
 *   - @ref VELO_LANG_SEVERITY_WARNING — the program is accepted, but it does
 *     something the compiler believes is a mistake (calling a deprecated task).
 *   - @ref VELO_LANG_SEVERITY_NOTE    — the program is accepted; a style/lint
 *     remark (a task without a docstring).
 *
 * An **error** is still sticky and first-one-wins, and still comes back through
 * the @ref velo_lang_eval_diag_t out-param every front-end entry point takes. A
 * **warning** or **note** never stops a pass: it is *accumulated* into a
 * @ref velo_lang_diag_list_t, so a single run reports all of them.
 *
 * A pass handed a list also puts its **error** in it. That makes the list the
 * one channel to report from — every diagnostic in one pass, in order, each
 * with its own source file — and leaves @ref velo_lang_eval_diag_t as the error
 * channel for a caller that wants no list. A caller with both must not print
 * both (see @ref velo_lang_diag_has_error).
 *
 * The severity a diagnostic is *reported* at is not the severity it was
 * *raised* at: @ref velo_lang_diag_policy_t promotes warnings and/or notes to
 * errors (`--warnings-as-errors` / `--notes-as-errors`). Promotion is applied
 * at report time by the driver, never by the pass that raised the diagnostic —
 * the front end has no policy in it.
 */
#ifndef VELO_LANG_DIAG_H
#define VELO_LANG_DIAG_H

#include <stdarg.h> /* uses: va_list (velo_lang_diag_vformat) */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* uses: FILE (the renderer) */

#include "velo/lang/value.h" /* uses: VELO_LANG_EVAL_ERROR_MAX */
#include "velo/types.h"      /* uses: velo_error_code_t */

/** @brief How serious a compile-time diagnostic is. Ordered most-severe first
 *         so a lower value is a stronger claim. */
typedef enum velo_lang_severity {
    VELO_LANG_SEVERITY_ERROR = 0, /**< The program is rejected. */
    VELO_LANG_SEVERITY_WARNING,   /**< Accepted, but probably a mistake. */
    VELO_LANG_SEVERITY_NOTE,      /**< Accepted; a lint/style remark. */
} velo_lang_severity_t;

/** @brief One compile-time diagnostic. @c error is the code the diagnostic
 *         would fail with if it were (or were promoted to) an error. */
typedef struct velo_lang_diag {
    velo_lang_severity_t severity; /**< As raised, before promotion. */
    velo_error_code_t error;       /**< Code to fail with, if it fails. */
    /**
     * The file @c line / @c col are in, or NULL for "the file being compiled"
     * (which the reporter names). Only a diagnostic raised in ANOTHER file
     * needs this — a multi-file program's merged AST has one program but
     * several sources, so a diagnostic about an imported module would otherwise
     * be misattributed to the entry file.
     *
     * OWNED (copied on add, released by @ref velo_lang_diag_list_destroy). It
     * has to be: the loader releases its file table — and with it every path —
     * before a failed load returns, so a diagnostic that merely borrowed one
     * would dangle by the time the caller reported it.
     */
    char *path;
    uint32_t line;                      /**< 1-based source line. */
    uint32_t col;                       /**< 1-based source column. */
    char msg[VELO_LANG_EVAL_ERROR_MAX]; /**< Human-readable detail. */
} velo_lang_diag_t;

/** @brief A growable list of diagnostics, in the order they were raised. */
typedef struct velo_lang_diag_list {
    velo_lang_diag_t *items; /**< Owned; NULL while empty. */
    size_t count;            /**< Number of diagnostics. */
    size_t cap;              /**< Allocated slots. */
} velo_lang_diag_list_t;

/** @brief Which non-error severities are to be treated as errors. */
typedef struct velo_lang_diag_policy {
    bool warnings_as_errors; /**< Report a warning as an error. */
    bool notes_as_errors;    /**< Report a note as an error. */
} velo_lang_diag_policy_t;

/** @brief Zero-initialise @p list (no allocation). */
void velo_lang_diag_list_init(velo_lang_diag_list_t *list);

/** @brief Release @p list's storage and reset it to empty. NULL-safe. */
void velo_lang_diag_list_destroy(velo_lang_diag_list_t *list);

/**
 * @brief Append a diagnostic to @p list, formatting @p fmt into its message.
 *
 * @p list may be NULL — a producer that is handed no list simply drops its
 * warnings/notes (the interpreters' own internal type-check pass does exactly
 * that), so a call site never needs to test for one.
 *
 * @return false only on allocation failure.
 */
bool velo_lang_diag_add(velo_lang_diag_list_t *list, velo_lang_severity_t sev,
                        velo_error_code_t code, uint32_t line, uint32_t col,
                        const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;

/**
 * @brief @ref velo_lang_diag_add for a diagnostic in @p path — a file OTHER
 *        than the one being compiled (an imported module).
 *
 * @p path is COPIED (the diagnostic outlives the loader's file table), and the
 * reporter prefers it over the path it was given, so the position is attributed
 * to the file it is actually in. A NULL @p path is exactly
 * @ref velo_lang_diag_add.
 */
bool velo_lang_diag_add_in(velo_lang_diag_list_t *list, const char *path,
                           velo_lang_severity_t sev, velo_error_code_t code,
                           uint32_t line, uint32_t col, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 7, 8)))
#endif
    ;

/** @brief The lowercase name of @p sev ("error"/"warning"/"note"). Never NULL.
 */
const char *velo_lang_severity_name(velo_lang_severity_t sev);

/** @brief The severity @p diag is *reported* at under @p policy: its own,
 *         unless the policy promotes it to @ref VELO_LANG_SEVERITY_ERROR.
 *         @p policy may be NULL (no promotion). */
velo_lang_severity_t
velo_lang_diag_severity(const velo_lang_diag_t *diag,
                        const velo_lang_diag_policy_t *policy);

/**
 * @brief Format a diagnostic message into @p buf (@p cap bytes, at least 4),
 *        vsnprintf-style. One that does not fit is cut at the last space that
 *        leaves room for a trailing `...`, never mid-word.
 */
void velo_lang_diag_vformat(char *buf, size_t cap, const char *fmt, va_list ap)
#if defined(__GNUC__)
    __attribute__((format(printf, 3, 0)))
#endif
    ;

/**
 * @brief Render one diagnostic to @p out as
 *        `velo: <path>:<line>:<col>: <severity>: <msg>`.
 *
 * @p path may be NULL (omitted) and @p line 0 (the position is omitted) — the
 * shape the front end uses for a whole-file complaint.
 */
void velo_lang_diag_print(FILE *out, const char *path, velo_lang_severity_t sev,
                          uint32_t line, uint32_t col, const char *msg);

/**
 * @brief Render every diagnostic in @p list to @p out under @p policy.
 *
 * @return how many of them are *reported* at error severity — either raised as
 *         one (the front end puts its error in the list too) or promoted by the
 *         policy. It does not tell the two apart; @ref velo_lang_diag_has_error
 *         does.
 */
size_t velo_lang_diag_report(const velo_lang_diag_list_t *list,
                             const velo_lang_diag_policy_t *policy,
                             const char *path, FILE *out);

/** @brief Whether @p list holds a diagnostic that was *raised* as an error —
 *         independent of any policy, which can only promote a weaker one. This
 *         is what tells "the front end recorded its error here" apart from "a
 *         warning or note was promoted", which report identically. */
bool velo_lang_diag_has_error(const velo_lang_diag_list_t *list);

/**
 * @brief The error code to fail an otherwise-**successful** check with, because
 *        @p policy promoted one of its diagnostics: the code of the first entry
 *        that reports at error severity, or @ref VELO_SUCCESS if none does.
 *
 * Meaningful only after a check that returned @ref VELO_SUCCESS: a failed one
 * has already put its raised error in the list, and this would hand that back
 * as though it were a promotion.
 */
velo_error_code_t
velo_lang_diag_promoted_error(const velo_lang_diag_list_t *list,
                              const velo_lang_diag_policy_t *policy);

#endif /* VELO_LANG_DIAG_H */
