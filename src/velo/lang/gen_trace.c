/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/gen_trace.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h> /* strlen, memcpy */

#include "velo/lang/exit_kind.h" /* velo_lang_exit_kind_t */
#include "velo/lang/print_stream.h"
#include "velo/task_stdio.h" /* velo_stdio_text_eol */

/* The VM's switch. A plain bool read at every hook: set once by the driver
 * before the run (the velo_lang_codegen_trace_declines posture). Native
 * never reads it -- its hooks exist only in C emitted under the flag. */
static bool g_gen_trace_on;

/* The per-process instance ordinal (DEC-568-9): MINT order, deterministic at
 * `--cores 1` on both backends; atomic because a `parallel for` at N > 1 may
 * mint from several schedulers at once (the ORDER across tasks is then class
 * U, the uniqueness is not). */
static atomic_uint_fast64_t g_gen_trace_next;

static const char *const g_mode_names[] = {
    [VELO_GEN_TRACE_LAZY] = "lazy",
    [VELO_GEN_TRACE_EAGER] = "eager",
    [VELO_GEN_TRACE_SPAWN] = "spawn",
};

static const char *const g_outcome_names[] = {
    [VELO_GEN_TRACE_DONE] = "done",
    [VELO_GEN_TRACE_FAIL] = "fail",
    [VELO_GEN_TRACE_FAULT] = "fault",
};

static const char *const g_why_names[VELO_GEN_TRACE_WHY_COUNT] = {
    [VELO_GEN_TRACE_WHY_EXHAUST] = "exhaust",
    [VELO_GEN_TRACE_WHY_BREAK] = "break",
    [VELO_GEN_TRACE_WHY_CONTINUE] = "continue",
    [VELO_GEN_TRACE_WHY_RETURN] = "return",
    [VELO_GEN_TRACE_WHY_FAIL] = "fail",
    [VELO_GEN_TRACE_WHY_PROP] = "prop",
    [VELO_GEN_TRACE_WHY_FAULT] = "fault",
    [VELO_GEN_TRACE_WHY_TASK_END] = "task-end",
};

void
velo_gen_trace_set_enabled(bool on)
{
    g_gen_trace_on = on;
    atomic_store_explicit(&g_gen_trace_next, 0, memory_order_relaxed);
}

bool
velo_gen_trace_enabled(void)
{
    return g_gen_trace_on;
}

/* THE ONE WRITER: `@g<inst>.<seq>:<ev> <decl><tail>\n` as ONE fwrite under
 * the print stream's line lock (G7 line atomicity), so a trace line is never
 * torn by a concurrent print and sits in program order with the task's own
 * lines. */
static void
gen_trace_line(velo_gen_trace_t *t, const char *ev, const char *tail)
{
    char line[256];
    t->seq++;
    const char *eol = velo_stdio_text_eol(); /* print's line end */
    size_t eol_len = strlen(eol);
    int n = snprintf(line, sizeof line - eol_len,
                     "@g%" PRIu64 ".%" PRIu32 ":%s %s%s", t->inst, t->seq, ev,
                     t->decl != NULL ? t->decl : "?", tail);
    if (n < 0) {
        return;
    }
    /* A truncated name still ends its line. */
    size_t len = (size_t)n < sizeof line - eol_len ? (size_t)n
                                                   : sizeof line - eol_len - 1;
    (void)snprintf(line + len, sizeof line - len, "%s", eol);
    len += eol_len;
    FILE *out = velo_lang_print_stream();
    velo_lang_print_line_lock();
    fwrite(line, 1, len, out);
    velo_lang_print_line_unlock();
}

void
velo_gen_trace_mint(velo_gen_trace_t *t, const char *decl, int mode,
                    uint64_t parent)
{
    t->inst =
        atomic_fetch_add_explicit(&g_gen_trace_next, 1, memory_order_relaxed) +
        1;
    t->seq = 0;
    t->k = 0;
    t->decl = decl;
    t->freed = false;
    char tail[64];
    const char *m =
        mode >= 0 && mode <= VELO_GEN_TRACE_SPAWN ? g_mode_names[mode] : "?";
    snprintf(tail, sizeof tail, " mode=%s parent=%" PRIu64, m, parent);
    gen_trace_line(t, "mint", tail);
}

void
velo_gen_trace_yield(velo_gen_trace_t *t)
{
    if (t->inst == 0 || t->freed) {
        return;
    }
    char tail[32];
    snprintf(tail, sizeof tail, " k=%" PRIu32, t->k++);
    gen_trace_line(t, "yield", tail);
}

void
velo_gen_trace_outcome(velo_gen_trace_t *t, int outcome)
{
    if (t->inst == 0 || t->freed) {
        return;
    }
    const char *ev = outcome >= 0 && outcome <= VELO_GEN_TRACE_FAULT
                         ? g_outcome_names[outcome]
                         : "?";
    gen_trace_line(t, ev, "");
}

void
velo_gen_trace_free(velo_gen_trace_t *t, int why)
{
    if (t->inst == 0 || t->freed) {
        return;
    }
    t->freed = true;
    char tail[32];
    const char *w =
        why >= 0 && why < VELO_GEN_TRACE_WHY_COUNT ? g_why_names[why] : "?";
    snprintf(tail, sizeof tail, " why=%s", w);
    gen_trace_line(t, "free", tail);
}

int
velo_gen_trace_why_of_exit(int exit_kind)
{
    switch (exit_kind) {
    case VELO_LANG_EXIT_RETURN:
        return VELO_GEN_TRACE_WHY_RETURN;
    case VELO_LANG_EXIT_FAIL:
        return VELO_GEN_TRACE_WHY_FAIL;
    case VELO_LANG_EXIT_PROPAGATE:
        return VELO_GEN_TRACE_WHY_PROP;
    case VELO_LANG_EXIT_CONTINUE:
        return VELO_GEN_TRACE_WHY_CONTINUE;
    default:
        return VELO_GEN_TRACE_WHY_BREAK;
    }
}
