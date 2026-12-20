/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file checkstats.c
 * @brief Opt-in front-end phase timings (`VELO_CHECK_STATS=1`).
 */
#include "velo/lang/checkstats.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/macros.h"
#include "velo/text_out.h"
#include "velo/timer.h"

atomic_bool velo_checkstats_on_;

/** Report names, indexed by velo_checkstats_phase_t. */
static const char *const g_phase_name[VELO_CHECKSTATS_PHASES] = {
    [VELO_CHECKSTATS_LEX] = "lex",
    [VELO_CHECKSTATS_PARSE] = "parse",
    [VELO_CHECKSTATS_LOAD] = "load",
    [VELO_CHECKSTATS_META_ACTIONS] = "meta_actions",
    [VELO_CHECKSTATS_DECLS] = "decls",
    [VELO_CHECKSTATS_SYNTH] = "synth",
    [VELO_CHECKSTATS_SIGS] = "sigs",
    [VELO_CHECKSTATS_INFER] = "infer",
    [VELO_CHECKSTATS_BODIES] = "bodies",
    [VELO_CHECKSTATS_MONO] = "mono",
    [VELO_CHECKSTATS_DEFER_WAITS] = "defer_waits",
    [VELO_CHECKSTATS_GEN_WAITS] = "gen_waits",
    [VELO_CHECKSTATS_DUNDER_WAITS] = "dunder_waits",
    [VELO_CHECKSTATS_DUNDER_RO] = "dunder_readonly",
    [VELO_CHECKSTATS_TLS_CTX] = "tls_ctx",
    [VELO_CHECKSTATS_PLACE] = "place",
    [VELO_CHECKSTATS_META_CHECK] = "meta_check",
    [VELO_CHECKSTATS_CHECK] = "check",
    [VELO_CHECKSTATS_COMPILE] = "compile",
    [VELO_CHECKSTATS_EMIT_C] = "emit_c",
};

static _Atomic uint64_t g_ns[VELO_CHECKSTATS_PHASES];
static _Atomic uint64_t g_calls[VELO_CHECKSTATS_PHASES];

static _Atomic uint64_t g_loops[VELO_CHECKSTATS_LOOP_BUCKETS];

void
velo_checkstats_loop(int passes)
{
    if (!velo_checkstats_enabled()) {
        return;
    }
    int b = passes < 1 ? 1 : passes;
    if (b > VELO_CHECKSTATS_LOOP_BUCKETS) {
        b = VELO_CHECKSTATS_LOOP_BUCKETS;
    }
    atomic_fetch_add_explicit(&g_loops[b - 1], 1, memory_order_relaxed);
}

/** Deepest nesting timed; a deeper begin/end pair is counted but not timed.
 *  A check nests a macro sub-check nests lex/parse: a handful deep. */
#define CHECKSTATS_MAX_DEPTH 32

typedef struct {
    velo_checkstats_phase_t phase;
    uint64_t start_ns;
    uint64_t child_ns; /**< wall time of the phases begun inside this one */
} checkstats_frame_t;

static VELO_THREAD_LOCAL checkstats_frame_t tl_stack[CHECKSTATS_MAX_DEPTH];
static VELO_THREAD_LOCAL unsigned tl_depth;

void
velo_checkstats_begin(velo_checkstats_phase_t phase)
{
    if (tl_depth < CHECKSTATS_MAX_DEPTH) {
        tl_stack[tl_depth].phase = phase;
        tl_stack[tl_depth].child_ns = 0;
        tl_stack[tl_depth].start_ns = velo_clock_host_ns();
    }
    tl_depth++;
}

void
velo_checkstats_end(velo_checkstats_phase_t phase)
{
    if (tl_depth == 0) {
        return; /* recording was switched on inside an open phase */
    }
    tl_depth--;
    if (tl_depth >= CHECKSTATS_MAX_DEPTH) {
        return;
    }
    checkstats_frame_t *f = &tl_stack[tl_depth];
    assert(f->phase == phase); /* begin/end pairs nest */
    (void)phase;
    uint64_t wall = velo_clock_host_ns() - f->start_ns;
    uint64_t self = wall > f->child_ns ? wall - f->child_ns : 0;
    atomic_fetch_add_explicit(&g_ns[f->phase], self, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_calls[f->phase], 1, memory_order_relaxed);
    if (tl_depth > 0) {
        tl_stack[tl_depth - 1].child_ns += wall;
    }
}

bool
velo_checkstats_dump(FILE *out)
{
    if (out == NULL || !velo_checkstats_enabled()) {
        return false;
    }
    uint64_t total = 0;
    bool any = false;
    for (int p = 0; p < VELO_CHECKSTATS_PHASES; p++) {
        uint64_t n = atomic_load_explicit(&g_calls[p], memory_order_relaxed);
        if (n == 0) {
            continue;
        }
        uint64_t ns = atomic_load_explicit(&g_ns[p], memory_order_relaxed);
        total += ns;
        any = true;
        velo_text_printf(out, "VELO_CHECK_STATS phase=%s n=%llu ns=%llu\n",
                         g_phase_name[p], (unsigned long long)n,
                         (unsigned long long)ns);
    }
    if (any) {
        uint64_t checks = atomic_load_explicit(&g_calls[VELO_CHECKSTATS_CHECK],
                                               memory_order_relaxed);
        velo_text_printf(out, "VELO_CHECK_STATS phase=total n=%llu ns=%llu\n",
                         (unsigned long long)checks, (unsigned long long)total);
        for (int b = 0; b < VELO_CHECKSTATS_LOOP_BUCKETS; b++) {
            uint64_t n =
                atomic_load_explicit(&g_loops[b], memory_order_relaxed);
            if (n != 0) {
                velo_text_printf(
                    out, "VELO_CHECK_LOOPS passes=%d%s n=%llu\n", b + 1,
                    b + 1 == VELO_CHECKSTATS_LOOP_BUCKETS ? "+" : "",
                    (unsigned long long)n);
            }
        }
    }
    return any;
}

static void
report_at_exit(void)
{
    (void)velo_checkstats_dump(stderr);
    fflush(stderr);
}

void
velo_checkstats_init(void)
{
    const char *v = getenv("VELO_CHECK_STATS");
    if (v == NULL || v[0] == '\0' || strcmp(v, "0") == 0 ||
        velo_checkstats_enabled()) {
        return;
    }
    atomic_store_explicit(&velo_checkstats_on_, true, memory_order_relaxed);
    (void)atexit(report_at_exit);
}
