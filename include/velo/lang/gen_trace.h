/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file gen_trace.h
 * @brief The generator TRACE ORACLE (docs/generators-design.md
 * §3): one line per generator event, written to the program's PRINT STREAM,
 * by BOTH backends.
 *
 * Output parity compares a program's own prints, so it cannot see whether a
 * generator ran lazily, in which order its instances were resumed, or whether
 * an abandoned instance was closed: a both-backends-eager revert passes every
 * parity case. Under `--trace-gen` each backend writes the machine's own
 * events into the SAME stream the program prints to, so the interleaving of
 * trace lines with the program's lines IS the laziness proof, and an
 * absolute pin of the merged stream catches a regression both backends share.
 *
 * The line format (§3.2) is the tagged-line discipline parity.sh's G-check
 * parses:
 *
 *     @g<inst>.<seq>:<ev> <decl>[ <field>=<value> ...]
 *
 * `<inst>` is a per-process ordinal in MINT order, `<seq>` the
 * instance's own event counter from 1, `<decl>` the generator's
 * backend-neutral name (the gen plan's NAME row,
 * velo_lang_gen_plan_decl_name in gen_plan.h). Events: `mint`,
 * `yield k=<n>`, `done`, `fail`, `fault`, `free why=<reason>`.
 *
 * ENABLING: the VM checks @ref velo_gen_trace_enabled at each
 * hook; the C backend EMITS its hooks only under `--emit-c --trace-gen`, so
 * shipped C pays nothing and the emitted calls below write unconditionally.
 *
 * OUT OF LINE on purpose (the velo_lang_fault_print precedent): the formatter
 * does I/O and owns the per-process instance counter, so it lives in one
 * compiled unit shared by vm.c and every generated translation unit, never in
 * a `static inline` header copy.
 */
#ifndef VELO_LANG_GEN_TRACE_H
#define VELO_LANG_GEN_TRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** One instance's trace state. Zero-initialised = not traced (an instance
 *  minted while the trace is off, or a native instance before its mint
 *  hook); every event on an untraced record is a no-op. */
typedef struct velo_gen_trace {
    uint64_t inst;    /**< the instance ordinal, 0 = untraced */
    uint32_t seq;     /**< the last event number written */
    uint32_t k;       /**< yields handed out so far */
    const char *decl; /**< the backend-neutral name (borrowed) */
    bool freed;       /**< its `free` was written: no event follows */
} velo_gen_trace_t;

/** How an instance was driven (the `mint` event's `mode=` field). */
typedef enum {
    VELO_GEN_TRACE_LAZY = 0, /**< a `for` pulls it one element at a time */
    VELO_GEN_TRACE_EAGER,    /**< a non-`for` use collects it to a list */
    VELO_GEN_TRACE_SPAWN     /**< a spawned child collects it */
} velo_gen_trace_mode_t;

/** How a pull ended (the outcome events). */
typedef enum {
    VELO_GEN_TRACE_DONE = 0, /**< clean exhaustion */
    VELO_GEN_TRACE_FAIL,     /**< a `fail E` or a propagated `!` */
    VELO_GEN_TRACE_FAULT     /**< a runtime fault (the latch set) */
} velo_gen_trace_outcome_t;

/** Why an instance ended (the `free` event's `why=` field). The VM's
 *  GEN_FREE carries one as its operand, chosen by the exit edge that emitted
 *  it. */
typedef enum {
    VELO_GEN_TRACE_WHY_EXHAUST = 0,
    VELO_GEN_TRACE_WHY_BREAK,
    VELO_GEN_TRACE_WHY_CONTINUE,
    VELO_GEN_TRACE_WHY_RETURN,
    VELO_GEN_TRACE_WHY_FAIL,
    VELO_GEN_TRACE_WHY_PROP,
    VELO_GEN_TRACE_WHY_FAULT,
    VELO_GEN_TRACE_WHY_TASK_END, /**< the VM's fini reaper only */
    VELO_GEN_TRACE_WHY_COUNT
} velo_gen_trace_why_t;

/**
 * @brief Turn the VM's trace on or off, and restart the instance ordinal.
 *
 * Process-wide and not synchronised: the driver sets it once before running
 * a program (`--trace-gen` / `VELO_GEN_TRACE=1`). Restarting the ordinal on
 * every call is what makes an in-process test's trace start at `@g1`.
 */
void velo_gen_trace_set_enabled(bool on);

/** @brief Whether the VM's hooks write (@ref velo_gen_trace_set_enabled). */
bool velo_gen_trace_enabled(void);

/**
 * @brief Mint @p t: take the next instance ordinal and write its `mint`.
 *
 * @param t      the instance's record (written whole).
 * @param decl   its backend-neutral name; borrowed for the record's life.
 * @param mode   how it is driven.
 * @param parent the ordinal of the instance whose body minted it, 0 for a
 *               task (always 0 for an eager or spawned instance).
 */
void velo_gen_trace_mint(velo_gen_trace_t *t, const char *decl, int mode,
                         uint64_t parent);

/** @brief Write `yield k=<n>` for @p t (its next element). */
void velo_gen_trace_yield(velo_gen_trace_t *t);

/** @brief Write the outcome event (@ref velo_gen_trace_outcome_t) for @p t. */
void velo_gen_trace_outcome(velo_gen_trace_t *t, int outcome);

/** @brief Write `free why=<why>` for @p t, once: a later call is a no-op, so
 *  every path that may end an instance can call it. */
void velo_gen_trace_free(velo_gen_trace_t *t, int why);

/**
 * @brief The `free why=` of an instance an exit edge leaves (THE ONE table
 *        both backends read: the VM's GEN_FREE operand, native's emitted
 *        close).
 *
 * @param exit_kind a velo_lang_exit_kind_t (exit_plan.h), as an int so this
 *        header stays light for the generated C that includes it.
 * @return its velo_gen_trace_why_t: return/fail/prop/continue, and break for
 *         a break or anything else. A level an edge leaves for an outer
 *         target ends for that edge's own reason.
 */
int velo_gen_trace_why_of_exit(int exit_kind);

#endif /* VELO_LANG_GEN_TRACE_H */
