/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file checkstats.h
 * @brief Opt-in front-end phase timings (`VELO_CHECK_STATS=1`).
 *
 * Reporting, not policy. With `VELO_CHECK_STATS=1` in the environment, each
 * front-end phase (lex, parse, the loader's own work, the recording check's
 * passes, the bytecode compile and the C emit) accumulates its wall time and
 * call count, and a report is printed to stderr at process exit, one line per
 * phase that ran:
 *
 *     VELO_CHECK_STATS phase=<name> n=<calls> ns=<self ns>
 *
 * followed by one `phase=total` line (n = recording checks run, ns = the sum
 * of every phase's self time), and the loop fixpoint's pass histogram
 * (@ref velo_checkstats_loop). `tools/compiler_report.sh` aggregates the
 * phase lines; a phase reader skips the histogram (its own first token).
 *
 * SELF time, not inclusive: phases nest (an f-string's sub-lex runs inside
 * the parse, a `@macro` expansion runs a whole check inside the body pass, the
 * C emit re-runs the check), and a phase's time excludes every phase begun
 * inside it, so the lines add up to the front end's wall time with nothing
 * counted twice.
 *
 * ZERO COST WHEN OFF: every site is wrapped in @ref VELO_CHECKSTATS_BEGIN /
 * @ref VELO_CHECKSTATS_END, which cost one load and a not-taken branch.
 * Mirrors the memory- and scheduler-stats hooks: opt-in
 * environment variable, one init function the executable calls, a report at
 * exit. The front end runs on one thread; the nesting stack is per thread and
 * the accumulators are atomic, so a second thread's check is counted, not
 * torn.
 */
#ifndef VELO_LANG_CHECKSTATS_H
#define VELO_LANG_CHECKSTATS_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>

/** @brief The timed front-end phases (report order). */
typedef enum {
    VELO_CHECKSTATS_LEX,          /**< velo_lexer_run */
    VELO_CHECKSTATS_PARSE,        /**< velo_parse */
    VELO_CHECKSTATS_LOAD,         /**< loader: resolve, read, merge */
    VELO_CHECKSTATS_META_ACTIONS, /**< `@` actions at the check's front */
    VELO_CHECKSTATS_DECLS,        /**< check: declaration pre-passes */
    VELO_CHECKSTATS_SYNTH,  /**< check: item-macro, @derive, ctor synthesis */
    VELO_CHECKSTATS_SIGS,   /**< check: Pass 1 signatures, consts */
    VELO_CHECKSTATS_INFER,  /**< check: Pass 1.5 return inference */
    VELO_CHECKSTATS_BODIES, /**< check: Pass 2 bodies */
    VELO_CHECKSTATS_MONO,   /**< check: Pass 2b monomorphization */
    VELO_CHECKSTATS_DEFER_WAITS,  /**< check: defer-body wait walk */
    VELO_CHECKSTATS_GEN_WAITS,    /**< check: generator wait walk */
    VELO_CHECKSTATS_DUNDER_WAITS, /**< check: dunder wait walk */
    VELO_CHECKSTATS_DUNDER_RO,    /**< check: dunder read-only walk */
    VELO_CHECKSTATS_TLS_CTX,      /**< check: TlsContext move walk */
    VELO_CHECKSTATS_PLACE,        /**< check: placement + receive stamps */
    VELO_CHECKSTATS_META_CHECK,   /**< check: `@` decorator pass */
    VELO_CHECKSTATS_CHECK,        /**< check: everything else (setup, free) */
    VELO_CHECKSTATS_COMPILE,      /**< bytecode compile */
    VELO_CHECKSTATS_EMIT_C,       /**< C emit (re-check excluded) */
    VELO_CHECKSTATS_PHASES        /**< count, not a phase */
} velo_checkstats_phase_t;

/** @brief The on/off flag; written only by @ref velo_checkstats_init. */
extern atomic_bool velo_checkstats_on_;

/** @brief True once @ref velo_checkstats_init enabled recording. A relaxed
 *         load: the flag is written before any front-end work starts. */
static inline bool
velo_checkstats_enabled(void)
{
    return atomic_load_explicit(&velo_checkstats_on_, memory_order_relaxed);
}

/**
 * @brief Enable recording if `VELO_CHECK_STATS` is set to a non-empty,
 *        non-"0" value, and register the at-exit report.
 * Call once at process start, before any front-end work. A no-op when the
 * variable is unset or recording is already on.
 */
void velo_checkstats_init(void);

/**
 * @brief Open @p phase on this thread (only when @ref
 *        velo_checkstats_enabled; use @ref VELO_CHECKSTATS_BEGIN).
 * Every begin must be closed by a @ref velo_checkstats_end of the same phase
 * on every path. Nesting deeper than an internal bound is not timed (the
 * matching end is then a no-op too).
 * @param phase The phase being entered.
 */
void velo_checkstats_begin(velo_checkstats_phase_t phase);

/**
 * @brief Close @p phase, adding its self time (its wall time minus that of
 *        every phase begun inside it) to the phase's total.
 * @param phase The phase being left; must be the innermost open one.
 */
void velo_checkstats_end(velo_checkstats_phase_t phase);

/**
 * @brief Print the report (format in the file comment) to @p out.
 * Prints nothing when recording is off or no phase ran.
 * @param out Destination stream; ignored if NULL.
 * @return True if anything was printed.
 */
bool velo_checkstats_dump(FILE *out);

/** @brief Buckets of the loop pass histogram: 1..N-1 passes, and N or more. */
#define VELO_CHECKSTATS_LOOP_BUCKETS 10

/**
 * @brief Count one loop check of the recording checker that took @p passes
 *        passes to reach its fixpoint. Reported after the
 *        phase lines, one line per non-empty bucket, under its own first
 *        token so a phase reader skips it:
 *
 *     VELO_CHECK_LOOPS passes=<k> n=<loop checks>
 *
 * (the last bucket is `passes=<N>+`). A no-op when recording is off.
 * @param passes Passes the loop took (1 = nothing diverged).
 */
void velo_checkstats_loop(int passes);

/** @brief Open a phase when recording is on (one load + branch when off). */
#define VELO_CHECKSTATS_BEGIN(phase)                                           \
    do {                                                                       \
        if (velo_checkstats_enabled()) {                                       \
            velo_checkstats_begin(phase);                                      \
        }                                                                      \
    } while (0)

/** @brief Close a phase opened by @ref VELO_CHECKSTATS_BEGIN. */
#define VELO_CHECKSTATS_END(phase)                                             \
    do {                                                                       \
        if (velo_checkstats_enabled()) {                                       \
            velo_checkstats_end(phase);                                        \
        }                                                                      \
    } while (0)

#endif /* VELO_LANG_CHECKSTATS_H */
