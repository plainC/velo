/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The recorded @extern plan's corpus cross-check (gitea #569 S2); the
 * contract is in extern_plan_xcheck.h. */

#include "extern_plan_xcheck.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/extern_ffi.h"
#include "velo/lang/extern_plan.h"

#include "unity.h"

/* Every event a backend announced, in order. */
static struct {
    velo_lang_extern_rec_event_t *v;
    size_t n;
    size_t cap;
    bool oom;
} g_ev;

static velo_lang_extern_plan_t *g_plan;
static extern_xcheck_stats_t g_stats;
static size_t g_failures;
static char g_first[512];

static void
xc_fail(const char *what, const char *fmt, ...)
{
    if (g_failures++ > 0) {
        return;
    }
    int n = snprintf(g_first, sizeof g_first, "%s: extern plan: ", what);
    va_list ap;
    va_start(ap, fmt);
    if (n >= 0 && (size_t)n < sizeof g_first) {
        (void)vsnprintf(g_first + n, sizeof g_first - (size_t)n, fmt, ap);
    }
    va_end(ap);
}

static void
note(void *ctx, const velo_lang_extern_rec_event_t *ev)
{
    (void)ctx;
    if (g_ev.n == g_ev.cap) {
        size_t cap = g_ev.cap == 0 ? 256 : g_ev.cap * 2;
        velo_lang_extern_rec_event_t *nv = realloc(g_ev.v, cap * sizeof(*nv));
        if (nv == NULL) {
            g_ev.oom = true;
            return;
        }
        g_ev.v = nv;
        g_ev.cap = cap;
    }
    g_ev.v[g_ev.n++] = *ev;
}

void
extern_xcheck_begin(const char *what, const velo_ast_node_t *prog)
{
    g_ev.n = 0;
    g_ev.oom = false;
    g_failures = 0;
    velo_lang_extern_plan_destroy(g_plan);
    g_plan = NULL;
    const velo_ast_node_t *bad = NULL;
    velo_error_code_t rc = velo_lang_extern_plan_create(prog, &g_plan, &bad);
    if (rc != VELO_SUCCESS) {
        xc_fail(what, "the plan refused a checked program at %u:%u (%d)",
                bad != NULL ? bad->line : 0, bad != NULL ? bad->col : 0,
                (int)rc);
        g_plan = NULL;
        return;
    }
    g_stats.decls += g_plan->n_decls;
    const velo_lang_extern_rec_sink_t sink = {.note = note, .ctx = NULL};
    velo_lang_extern_rec_install(&sink);
}

static const char *
bname(unsigned backend)
{
    return backend == VELO_LANG_EXTERN_REC_VM ? "VM" : "native";
}

/* Compare one lowering, events [@p from, @p to) after its BEGIN at
 * @p begin, against its declaration's plan. */
static void
compare_run(const char *what, size_t begin, size_t from, size_t to)
{
    const velo_lang_extern_rec_event_t *b = &g_ev.v[begin];
    const velo_ast_node_t *d = b->decl;
    const velo_lang_extern_decl_plan_t *dp =
        velo_lang_extern_plan_find(g_plan, d);
    if (dp == NULL || dp->coroutine) {
        xc_fail(what, "%s lowers '%.*s'@%u, which the plan does not know",
                bname(b->backend), (int)d->text_len, d->text, d->line);
        return;
    }
    if (b->backend == VELO_LANG_EXTERN_REC_VM) {
        g_stats.vm_lowerings++;
    } else {
        g_stats.native_lowerings++;
    }
    uint32_t nslot = 0;
    for (size_t i = from; i < to; i++) {
        const velo_lang_extern_rec_event_t *e = &g_ev.v[i];
        if (e->kind == VELO_LANG_EXTERN_REC_RET) {
            if (e->ctype != dp->ret.kind ||
                (e->sdecl != NULL && e->sdecl != dp->ret.sdecl)) {
                xc_fail(what,
                        "%s '%.*s'@%u: the return lowers as %s, the plan "
                        "says %s",
                        bname(b->backend), (int)d->text_len, d->text, d->line,
                        velo_lang_extern_kind_name(e->ctype),
                        velo_lang_extern_kind_name(dp->ret.kind));
            }
            continue;
        }
        if (e->c_index != nslot || nslot >= dp->nslots) {
            xc_fail(what,
                    "%s '%.*s'@%u: C argument %u lowered at position %u; "
                    "the plan has %u slots",
                    bname(b->backend), (int)d->text_len, d->text, d->line,
                    e->c_index, nslot, (unsigned)dp->nslots);
            return;
        }
        const velo_lang_extern_slot_t *s = &dp->slots[nslot];
        bool ok = e->ctype == s->kind && e->param == s->param &&
                  e->out == s->out && (!s->out || e->out_kind == s->out_kind) &&
                  (e->sdecl == NULL || e->sdecl == s->sdecl);
        if (!ok) {
            xc_fail(what,
                    "%s '%.*s'@%u: C argument %u lowers as %s%s (param %u), "
                    "the plan says %s%s (param %u)",
                    bname(b->backend), (int)d->text_len, d->text, d->line,
                    nslot, velo_lang_extern_kind_name(e->ctype),
                    e->out ? " out" : "", e->param,
                    velo_lang_extern_kind_name(s->kind), s->out ? " out" : "",
                    (unsigned)s->param);
            return;
        }
        if (b->backend == VELO_LANG_EXTERN_REC_NATIVE &&
            (s->kind == VELO_EXTERN_ARRAY_LEN ||
             s->kind == VELO_EXTERN_EMIT_ENV)) {
            g_stats.native_fanouts++;
        }
        g_stats.slots++;
        nslot++;
    }
    if (nslot != dp->nslots) {
        xc_fail(what, "%s '%.*s'@%u: %u C arguments lowered, the plan has %u",
                bname(b->backend), (int)d->text_len, d->text, d->line, nslot,
                (unsigned)dp->nslots);
    }
}

void
extern_xcheck_end(const char *what, bool vm_ok, bool native_ok)
{
    velo_lang_extern_rec_install(NULL);
    if (g_ev.oom) {
        xc_fail(what, "out of memory recording");
    }
    if (g_plan != NULL && g_failures == 0) {
        size_t i = 0;
        while (i < g_ev.n) {
            if (g_ev.v[i].kind != VELO_LANG_EXTERN_REC_BEGIN) {
                xc_fail(what, "an event outside a lowering");
                break;
            }
            size_t j = i + 1;
            while (j < g_ev.n && g_ev.v[j].kind != VELO_LANG_EXTERN_REC_BEGIN) {
                j++;
            }
            unsigned be = g_ev.v[i].backend;
            if ((be == VELO_LANG_EXTERN_REC_VM && vm_ok) ||
                (be == VELO_LANG_EXTERN_REC_NATIVE && native_ok)) {
                compare_run(what, i, i + 1, j);
            }
            i = j;
        }
    }
    velo_lang_extern_plan_destroy(g_plan);
    g_plan = NULL;
    g_ev.n = 0;
    if (g_failures > 0) {
        g_failures = 0;
        TEST_FAIL_MESSAGE(g_first);
    }
}

const extern_xcheck_stats_t *
extern_xcheck_stats(void)
{
    return &g_stats;
}

void
extern_xcheck_fini(void)
{
    free(g_ev.v);
    g_ev.v = NULL;
    g_ev.n = g_ev.cap = 0;
    velo_lang_extern_plan_destroy(g_plan);
    g_plan = NULL;
}
