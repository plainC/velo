/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file extern_plan_xcheck.h
 * @brief The recorded `@extern` plan's cross-check (gitea #569 S2), linked
 *        into test_lang_exit_plan so it rides the exit plan's corpus
 *        harness: one compile of every corpus program under both recorders.
 *
 * Around a program's two compiles: @ref extern_xcheck_begin builds the
 * extern plan of the checked program (before the C backend re-checks it) and
 * installs the extern_plan.h recorder; @ref extern_xcheck_end uninstalls it
 * and compares every lowering each backend announced against the plan, C
 * argument by C argument: the C index (each backend counts its own -- native
 * fans a counted buffer and an `Emit[T]` out to two arguments itself), the
 * ABI kind, the declared parameter, an `Out[T]`'s flag and pointee kind, the
 * struct a slot marshals (when the backend names one), and the C arity; and
 * the return's kind and struct. A lowering of an `@extern` the plan does not
 * know fails too. Failures are recorded while the backends run and reported
 * by extern_xcheck_end. Debug builds only.
 */
#ifndef VELO_TEST_EXTERN_PLAN_XCHECK_H
#define VELO_TEST_EXTERN_PLAN_XCHECK_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"

/** Running totals, for the corpus floors. */
typedef struct extern_xcheck_stats {
    size_t decls;            /**< `@extern` declarations planned */
    size_t vm_lowerings;     /**< VM descriptors compared */
    size_t native_lowerings; /**< native C calls compared */
    size_t slots;            /**< C arguments compared (both backends) */
    size_t native_fanouts;   /**< ARRAY_LEN / EMIT_ENV slots native emitted */
} extern_xcheck_stats_t;

/** Build the extern plan of checked program @p prog and install the
 * recorder. */
void extern_xcheck_begin(const char *what, const velo_ast_node_t *prog);

/** Uninstall the recorder and compare; @p vm_ok / @p native_ok say which
 * backend compiled the program (a failed one is not compared). Fails the
 * current test on the first disagreement. */
void extern_xcheck_end(const char *what, bool vm_ok, bool native_ok);

/** The totals so far. */
const extern_xcheck_stats_t *extern_xcheck_stats(void);

/** Release the harness's buffers (end of the test binary). */
void extern_xcheck_fini(void);

#endif /* VELO_TEST_EXTERN_PLAN_XCHECK_H */
