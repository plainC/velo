/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The generator plan's cross-check (gitea #568 S1); the contract is
 * gen_plan_xcheck.h's. */

#include "gen_plan_xcheck.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/gen_plan.h"

#include "unity.h"

/* ------------------------------------------------------------ storage --- */

typedef struct {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *node;
    uint32_t ordinal;
    int32_t pc;
    const velo_ast_node_t **loops; /* owned copy */
    uint32_t nloops;
} xpt_t;

typedef struct {
    unsigned backend;
    const velo_ast_node_t *decl;
    const velo_ast_node_t *node;
    velo_lang_gen_storage_t storage;
    bool eager;
} xsite_t;

typedef struct {
    const velo_ast_node_t *decl;
    char *name; /* owned copy */
    uint32_t len;
    uint32_t ordinal; /* PERSIST: the resume point (0 for a re-read) */
} xpersist_t;

typedef struct {
    const velo_ast_node_t *decl;
    int32_t slot;
    const velo_ast_node_t *node;
} xhidden_t;

#define XC_ARR(T)                                                              \
    struct {                                                                   \
        T *v;                                                                  \
        size_t n;                                                              \
        size_t cap;                                                            \
    }

static struct {
    const char *what;
    XC_ARR(velo_lang_gen_plan_t *) plans;
    XC_ARR(xpt_t) vm_pending;
    XC_ARR(xpt_t) native_points;
    XC_ARR(xsite_t) sites;
    XC_ARR(xpersist_t) persists;
    XC_ARR(xhidden_t) hidden;
    XC_ARR(xpersist_t) rereads; /* decl + name; node in xreread_nodes */
    XC_ARR(const velo_ast_node_t *) reread_loops;
    XC_ARR(const velo_ast_node_t *) chunked; /* decls whose chunk was seen */
    size_t failures;
    char first[600];
    gen_xcheck_stats_t stats;
} g_xc;

#define XC_PUSH(arr, val)                                                      \
    do {                                                                       \
        if ((arr).n == (arr).cap) {                                            \
            size_t nc_ = (arr).cap == 0 ? 16 : (arr).cap * 2;                  \
            void *nv_ = realloc((void *)(arr).v, nc_ * sizeof *(arr).v);       \
            TEST_ASSERT_NOT_NULL(nv_);                                         \
            memcpy((void *)&(arr).v, (const void *)&nv_, sizeof nv_);          \
            (arr).cap = nc_;                                                   \
        }                                                                      \
        (arr).v[(arr).n++] = (val);                                            \
    } while (0)

static void
xc_fail(const char *fmt, ...)
{
    if (g_xc.failures++ > 0) {
        return;
    }
    int at = snprintf(g_xc.first, sizeof g_xc.first, "%s: ", g_xc.what);
    if (at < 0 || (size_t)at >= sizeof g_xc.first) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_xc.first + at, sizeof g_xc.first - (size_t)at, fmt, ap);
    va_end(ap);
}

static const velo_lang_gen_plan_t *
xc_plan(const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < g_xc.plans.n; i++) {
        if (g_xc.plans.v[i]->decl == decl) {
            return g_xc.plans.v[i];
        }
    }
    return NULL;
}

static const char *
xc_name(const velo_lang_gen_plan_t *p)
{
    return p != NULL ? p->name : "?";
}

static bool
xc_has_live(const velo_lang_gen_plan_t *p, const velo_lang_gen_point_t *pt,
            velo_lang_gen_live_kind_t kind, const char *name, uint32_t len,
            const velo_ast_node_t *node)
{
    for (uint32_t k = 0; k < pt->nlive; k++) {
        const velo_lang_gen_live_t *lv = &p->live[pt->live_first + k];
        if (lv->kind != kind) {
            continue;
        }
        if (kind == VELO_LANG_GEN_LIVE_LOCAL) {
            if (lv->name_len == len && memcmp(lv->name, name, len) == 0) {
                return true;
            }
        } else if (lv->node == node) {
            return true;
        }
    }
    return false;
}

static bool
xc_loops_equal(const velo_lang_gen_plan_t *p, const velo_lang_gen_point_t *pt,
               const xpt_t *x)
{
    if (pt->nloops != x->nloops) {
        return false;
    }
    for (uint32_t l = 0; l < pt->nloops; l++) {
        if (p->loops[pt->loops_first + l] != x->loops[l]) {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------- the bytecode's liveness --- */

/* One chunk's backward liveness: live_in[i] for every instruction, one bit
 * per local slot then per scope-mark slot. */
typedef struct {
    size_t nbits;
    size_t words;
    uint64_t *in; /* count * words */
} xlive_t;

static void
xc_succ(const velo_chunk_t *ch, size_t i, int32_t succ[2], int *ns)
{
    const velo_instr_t *in = &ch->code[i];
    *ns = 0;
    switch (in->op) {
    case VELO_OP_RETURN:
    case VELO_OP_RETURN_W: /* a two-slot return (gitea #72 S4e) */
    case VELO_OP_HALT:
    case VELO_OP_CANCEL_END: /* a close landing's end (gitea #568 S4) */
        return;
    case VELO_OP_JUMP:
        succ[(*ns)++] = in->arg;
        return;
    case VELO_OP_FOR_ITER:
        succ[(*ns)++] = (int32_t)i + 1;
        succ[(*ns)++] = VELO_CONTAINER_COUNT(in->arg);
        return;
    default:
        break;
    }
    succ[(*ns)++] = (int32_t)i + 1;
    const velo_op_info_t *info = velo_op_info(in->op);
    if (info != NULL && info->arg_kind == VELO_OPARG_TARGET) {
        succ[(*ns)++] = in->arg; /* a conditional jump's other edge */
    }
}

static bool
xc_live_compute(const velo_chunk_t *ch, xlive_t *lv)
{
    lv->nbits = ch->nlocals + ch->nscope_slots;
    lv->words = (lv->nbits + 63) / 64;
    if (lv->words == 0) {
        lv->words = 1;
    }
    lv->in = (uint64_t *)calloc(ch->count * lv->words + 1, sizeof *lv->in);
    uint64_t *tmp = (uint64_t *)calloc(lv->words, sizeof *tmp);
    if (lv->in == NULL || tmp == NULL) {
        free(tmp);
        return false;
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = ch->count; i > 0; i--) {
            size_t at = i - 1;
            memset(tmp, 0, lv->words * sizeof *tmp);
            int32_t succ[2];
            int ns;
            xc_succ(ch, at, succ, &ns);
            for (int s = 0; s < ns; s++) {
                if (succ[s] >= 0 && (size_t)succ[s] < ch->count) {
                    const uint64_t *o = &lv->in[(size_t)succ[s] * lv->words];
                    for (size_t w = 0; w < lv->words; w++) {
                        tmp[w] |= o[w];
                    }
                }
            }
            const velo_instr_t *in = &ch->code[at];
            int32_t def = -1;
            int32_t use = -1;
            switch (in->op) {
            case VELO_OP_STORE:
            case VELO_OP_STORE_W: /* a cell row: its LOW slot names the local
                                   * (the HI twin is a nameless row) */
                def = in->arg;
                break;
            case VELO_OP_LOAD:
            case VELO_OP_LOAD_W:
                use = in->arg;
                break;
            case VELO_OP_COW_LOCAL:
                use = VELO_COW_LOCAL_SLOT(in->arg);
                break;
            case VELO_OP_SCOPE_MARK:
                def = (int32_t)ch->nlocals + in->arg;
                break;
            case VELO_OP_SCOPE_REWIND:
                use = (int32_t)ch->nlocals + in->arg;
                break;
            default:
                break;
            }
            if (def >= 0 && (size_t)def < lv->nbits) {
                tmp[def / 64] &= ~(UINT64_C(1) << (def % 64));
            }
            if (use >= 0 && (size_t)use < lv->nbits) {
                tmp[use / 64] |= UINT64_C(1) << (use % 64);
            }
            uint64_t *cur = &lv->in[at * lv->words];
            if (memcmp(cur, tmp, lv->words * sizeof *tmp) != 0) {
                memcpy(cur, tmp, lv->words * sizeof *tmp);
                changed = true;
            }
        }
    }
    free(tmp);
    return true;
}

/* ------------------------------------------------------- the VM side --- */

static bool
xc_chunked(const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < g_xc.chunked.n; i++) {
        if (g_xc.chunked.v[i] == decl) {
            return true;
        }
    }
    return false;
}

static const velo_ast_node_t *
xc_hidden(const velo_ast_node_t *decl, int32_t slot)
{
    for (size_t i = 0; i < g_xc.hidden.n; i++) {
        if (g_xc.hidden.v[i].decl == decl && g_xc.hidden.v[i].slot == slot) {
            return g_xc.hidden.v[i].node;
        }
    }
    return NULL;
}

/* One finished generator chunk: its points against the plan, then the
 * bytecode's own liveness after each against the plan's live set. */
static void
xc_vm_chunk(const velo_ast_node_t *decl, const velo_chunk_t *ch)
{
    const velo_lang_gen_plan_t *p = xc_plan(decl);
    if (p == NULL) {
        xc_fail("VM: a generator chunk with no plan (%.*s)",
                (int)decl->text_len, decl->text);
        return;
    }
    XC_PUSH(g_xc.chunked, decl);
    g_xc.stats.plans++;
    /* This chunk's points, in emission order. */
    size_t next = 0; /* the next plan point */
    for (size_t i = 0; i < g_xc.vm_pending.n; i++) {
        const xpt_t *x = &g_xc.vm_pending.v[i];
        if (x->decl != decl) {
            continue;
        }
        const velo_lang_gen_point_t *pt = velo_lang_gen_plan_point(p, x->node);
        if (pt == NULL) {
            xc_fail("VM: %s: an unplanned GEN_YIELD for the yield at %u:%u",
                    xc_name(p), x->node->line, x->node->col);
            return;
        }
        if (next >= p->n_points || p->points[next].node != x->node) {
            xc_fail("VM: %s: GEN_YIELD #%u is the yield at %u:%u, the plan's "
                    "next resume point is %s",
                    xc_name(p), x->ordinal, x->node->line, x->node->col,
                    next < p->n_points ? "another yield" : "none");
            return;
        }
        next++;
        if (!xc_loops_equal(p, pt, x)) {
            xc_fail("VM: %s: resume point #%u (%u:%u) has %u open loops, the "
                    "plan %u (or another loop)",
                    xc_name(p), pt->ordinal, x->node->line, x->node->col,
                    x->nloops, pt->nloops);
            return;
        }
    }
    if (next != p->n_points) {
        xc_fail("VM: %s: the plan's resume point #%u was never emitted",
                xc_name(p), p->points[next].ordinal);
        return;
    }
    for (size_t k = 0; k < p->n_points; k++) {
        const velo_lang_gen_point_t *pt = &p->points[k];
        bool seen = false;
        for (size_t i = 0; i < g_xc.vm_pending.n && !seen; i++) {
            seen = g_xc.vm_pending.v[i].decl == decl &&
                   g_xc.vm_pending.v[i].node == pt->node;
        }
        if (!seen) {
            xc_fail("VM: %s: resume point #%u (%u:%u) was never emitted",
                    xc_name(p), pt->ordinal, pt->node->line, pt->node->col);
            return;
        }
    }
    /* The liveness witness. */
    xlive_t lv = {0};
    TEST_ASSERT_TRUE(xc_live_compute(ch, &lv));
    for (size_t i = 0; i < g_xc.vm_pending.n; i++) {
        const xpt_t *x = &g_xc.vm_pending.v[i];
        if (x->decl != decl) {
            continue;
        }
        const velo_lang_gen_point_t *pt = velo_lang_gen_plan_point(p, x->node);
        g_xc.stats.vm_points++;
        for (uint32_t k = 0; k < pt->nlive; k++) {
            g_xc.stats.plan_locals +=
                p->live[pt->live_first + k].kind == VELO_LANG_GEN_LIVE_LOCAL;
        }
        size_t after = (size_t)x->pc + 1;
        if (after >= ch->count) {
            continue; /* nothing follows: nothing is live */
        }
        /* Live after the yield: what the resume reads, PLUS what its CLOSE
         * landing reads (gitea #568 S4: the abandonment edge, keyed in
         * cancel_heads on the resume pc) -- the armed-defer rule's bytecode
         * witness since the close exists in the bytecode. */
        uint64_t *set = (uint64_t *)calloc(lv.words, sizeof *set);
        TEST_ASSERT_NOT_NULL(set);
        memcpy(set, &lv.in[after * lv.words], lv.words * sizeof *set);
        for (size_t h = 0; h < ch->ncancel_heads; h++) {
            uint32_t land = ch->cancel_heads[h].landing_pc;
            if (ch->cancel_heads[h].resume_pc == after &&
                land != VELO_CANCEL_HEAD_END && land < ch->count) {
                g_xc.stats.close_landings++;
                for (size_t w = 0; w < lv.words; w++) {
                    set[w] |= lv.in[(size_t)land * lv.words + w];
                }
            }
        }
        for (size_t b = 0; b < lv.nbits; b++) {
            if (((set[b / 64] >> (b % 64)) & 1u) == 0) {
                continue;
            }
            if (b < ch->nlocals) {
                const velo_local_entry_t *e = &ch->locals[b];
                if (e->len > 0) {
                    g_xc.stats.witness_locals++;
                    if (!xc_has_live(p, pt, VELO_LANG_GEN_LIVE_LOCAL, e->name,
                                     e->len, NULL)) {
                        xc_fail("VM: %s: `%.*s` is live after GEN_YIELD #%u "
                                "(%u:%u) but not in the plan's live set",
                                xc_name(p), (int)e->len, e->name, x->ordinal,
                                x->node->line, x->node->col);
                    }
                    continue;
                }
                g_xc.stats.witness_hidden++;
                const velo_ast_node_t *loop = xc_hidden(decl, (int32_t)b);
                if (loop == NULL ||
                    !xc_has_live(p, pt, VELO_LANG_GEN_LIVE_GEN_SLOT, NULL, 0,
                                 loop)) {
                    xc_fail("VM: %s: anonymous slot %zu is live after "
                            "GEN_YIELD #%u (%u:%u) and the plan names no "
                            "hidden slot for it",
                            xc_name(p), b, x->ordinal, x->node->line,
                            x->node->col);
                }
                continue;
            }
            g_xc.stats.witness_hidden++;
            size_t d = b - ch->nlocals;
            if (d >= x->nloops ||
                !xc_has_live(p, pt, VELO_LANG_GEN_LIVE_SCOPE_MARK, NULL, 0,
                             x->loops[d])) {
                xc_fail("VM: %s: scope-mark slot %zu is live after GEN_YIELD "
                        "#%u (%u:%u) but not in the plan's live set",
                        xc_name(p), d, x->ordinal, x->node->line, x->node->col);
            }
        }
        free(set);
    }
    free(lv.in);
}

/* ------------------------------------------------------- the sink --- */

static void
xc_note(void *ctx, const velo_lang_gen_rec_event_t *ev)
{
    (void)ctx;
    if (ev->decl == NULL) {
        return; /* an unchecked compile: no plan */
    }
    switch (ev->kind) {
    case VELO_LANG_GEN_REC_POINT: {
        xpt_t x = {.decl = ev->decl,
                   .node = ev->node,
                   .ordinal = ev->ordinal,
                   .pc = ev->pc,
                   .nloops = ev->nloops};
        if (ev->nloops > 0) {
            x.loops =
                (const velo_ast_node_t **)malloc(ev->nloops * sizeof *x.loops);
            TEST_ASSERT_NOT_NULL(x.loops);
            memcpy((void *)x.loops, (const void *)ev->loops,
                   ev->nloops * sizeof *x.loops);
        }
        if (ev->backend == VELO_LANG_GEN_REC_VM) {
            XC_PUSH(g_xc.vm_pending, x);
        } else {
            XC_PUSH(g_xc.native_points, x);
        }
        return;
    }
    case VELO_LANG_GEN_REC_SITE: {
        xsite_t s = {.backend = ev->backend,
                     .decl = ev->decl,
                     .node = ev->node,
                     .storage = ev->storage,
                     .eager = ev->eager};
        XC_PUSH(g_xc.sites, s);
        return;
    }
    case VELO_LANG_GEN_REC_PERSIST: {
        xpersist_t s = {
            .decl = ev->decl, .len = ev->name_len, .ordinal = ev->ordinal};
        s.name = (char *)malloc(ev->name_len + 1);
        TEST_ASSERT_NOT_NULL(s.name);
        memcpy(s.name, ev->name, ev->name_len);
        s.name[ev->name_len] = '\0';
        XC_PUSH(g_xc.persists, s);
        return;
    }
    case VELO_LANG_GEN_REC_HIDDEN: {
        xhidden_t h = {.decl = ev->decl, .slot = ev->slot, .node = ev->node};
        XC_PUSH(g_xc.hidden, h);
        return;
    }
    case VELO_LANG_GEN_REC_CHUNK:
        xc_vm_chunk(ev->decl, ev->chunk);
        return;
    case VELO_LANG_GEN_REC_REREAD: {
        xpersist_t r = {.decl = ev->decl, .len = ev->name_len};
        r.name = (char *)malloc(ev->name_len + 1);
        TEST_ASSERT_NOT_NULL(r.name);
        memcpy(r.name, ev->name, ev->name_len);
        r.name[ev->name_len] = '\0';
        XC_PUSH(g_xc.rereads, r);
        XC_PUSH(g_xc.reread_loops, ev->node);
        return;
    }
    default:
        return;
    }
}

/* --------------------------------------------------- the native side --- */

/* Did native's step persist local @p name at resume point @p ordinal? */
static bool
xc_persisted(const velo_ast_node_t *decl, uint32_t ordinal, const char *name,
             uint32_t len)
{
    for (size_t i = 0; i < g_xc.persists.n; i++) {
        const xpersist_t *s = &g_xc.persists.v[i];
        if (s->decl == decl && s->ordinal == ordinal && s->len == len &&
            memcmp(s->name, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* The RANGE `for` live entry @p lv is the CURSOR of, or NULL (an indexed
 * or lazy loop, or another kind): its loop variable is what native
 * persists with the cursor (gen_plan.h's live-set rule (c), S2). Read off
 * the AST, independently of the emitter's own indexed test. */
static const velo_ast_node_t *
xc_range_cursor_for(const velo_lang_gen_live_t *lv)
{
    const velo_ast_node_t *it =
        lv->kind == VELO_LANG_GEN_LIVE_CURSOR && lv->node != NULL ? lv->node->b
                                                                  : NULL;
    return it != NULL && it->kind == VELO_AST_CALL &&
                   it->aux == VELO_AST_CALL_BUILTIN_RANGE
               ? lv->node
               : NULL;
}

/* Is @p name the loop variable of a range CURSOR entry of point @p pt? */
static bool
xc_range_cursor_var(const velo_lang_gen_plan_t *p,
                    const velo_lang_gen_point_t *pt, const char *name,
                    uint32_t len)
{
    for (uint32_t k = 0; k < pt->nlive; k++) {
        const velo_ast_node_t *f =
            xc_range_cursor_for(&p->live[pt->live_first + k]);
        if (f != NULL && f->text_len == len &&
            memcmp(f->text, name, len) == 0) {
            return true;
        }
    }
    return false;
}

static void
xc_native_points(void)
{
    for (size_t i = 0; i < g_xc.native_points.n; i++) {
        const xpt_t *x = &g_xc.native_points.v[i];
        const velo_lang_gen_plan_t *p = xc_plan(x->decl);
        const velo_lang_gen_point_t *pt =
            p != NULL ? velo_lang_gen_plan_point(p, x->node) : NULL;
        if (pt == NULL) {
            xc_fail("native: %s: state %u is the yield at %u:%u, which the "
                    "plan does not number",
                    xc_name(p), x->ordinal, x->node->line, x->node->col);
            return;
        }
        if (pt->ordinal != x->ordinal) {
            xc_fail("native: %s: the yield at %u:%u is state %u, the plan's "
                    "resume point #%u",
                    xc_name(p), x->node->line, x->node->col, x->ordinal,
                    pt->ordinal);
            return;
        }
        if (!xc_loops_equal(p, pt, x)) {
            xc_fail("native: %s: state %u (%u:%u) sits in %u step loops, the "
                    "plan's point in %u (or another loop)",
                    xc_name(p), x->ordinal, x->node->line, x->node->col,
                    x->nloops, pt->nloops);
            return;
        }
        g_xc.stats.native_points++;
        for (uint32_t k = 0; k < pt->nlive; k++) {
            const velo_lang_gen_live_t *lv = &p->live[pt->live_first + k];
            if (lv->kind != VELO_LANG_GEN_LIVE_LOCAL) {
                continue;
            }
            if (!xc_persisted(x->decl, x->ordinal, lv->name, lv->name_len)) {
                xc_fail("native: %s: live `%.*s` at state %u is not "
                        "persisted there",
                        xc_name(p), (int)lv->name_len, lv->name, x->ordinal);
                return;
            }
            g_xc.stats.native_persisted++;
        }
        /* NATIVE READS THE SAME ROWS (gitea #568 S2): what the step
         * persists at this point is EXACTLY the plan's set -- every LOCAL
         * entry (above), every range cursor's loop variable, and nothing
         * else. */
        for (uint32_t k = 0; k < pt->nlive; k++) {
            const velo_ast_node_t *f =
                xc_range_cursor_for(&p->live[pt->live_first + k]);
            if (f != NULL &&
                !xc_persisted(x->decl, x->ordinal, f->text, f->text_len)) {
                xc_fail("native: %s: the range cursor `%.*s` at state %u is "
                        "not persisted there",
                        xc_name(p), (int)f->text_len, f->text, x->ordinal);
                return;
            }
        }
        for (size_t q = 0; q < g_xc.persists.n; q++) {
            const xpersist_t *ps = &g_xc.persists.v[q];
            if (ps->decl != x->decl || ps->ordinal != x->ordinal) {
                continue;
            }
            if (!xc_has_live(p, pt, VELO_LANG_GEN_LIVE_LOCAL, ps->name, ps->len,
                             NULL) &&
                !xc_range_cursor_var(p, pt, ps->name, ps->len)) {
                xc_fail("native: %s: state %u persists `%s`, which the "
                        "plan's live set does not hold",
                        xc_name(p), x->ordinal, ps->name);
                return;
            }
            g_xc.stats.native_exact++;
        }
    }
    /* What a step loop's head re-reads every pass is live at every point
     * inside that loop (an indexed iterable, a range's step). */
    for (size_t r = 0; r < g_xc.rereads.n; r++) {
        const xpersist_t *rr = &g_xc.rereads.v[r];
        const velo_ast_node_t *loop = g_xc.reread_loops.v[r];
        const velo_lang_gen_plan_t *p = xc_plan(rr->decl);
        for (size_t k = 0; p != NULL && k < p->n_points; k++) {
            const velo_lang_gen_point_t *pt = &p->points[k];
            bool inside = false;
            for (uint32_t l = 0; l < pt->nloops && !inside; l++) {
                inside = p->loops[pt->loops_first + l] == loop;
            }
            if (inside && !xc_has_live(p, pt, VELO_LANG_GEN_LIVE_LOCAL,
                                       rr->name, rr->len, NULL)) {
                xc_fail("native: %s: the step re-reads `%s` at the head of "
                        "the loop at %u:%u, but resume point #%u inside it "
                        "does not keep it live",
                        xc_name(p), rr->name, loop->line, loop->col,
                        pt->ordinal);
                return;
            }
        }
        g_xc.stats.native_rereads++;
    }
    /* Every plan point of a generator whose step was emitted is a state. */
    for (size_t i = 0; i < g_xc.plans.n; i++) {
        const velo_lang_gen_plan_t *p = g_xc.plans.v[i];
        bool emitted = false;
        for (size_t j = 0; j < g_xc.native_points.n && !emitted; j++) {
            emitted = g_xc.native_points.v[j].decl == p->decl;
        }
        for (size_t k = 0; emitted && k < p->n_points; k++) {
            bool seen = false;
            for (size_t j = 0; j < g_xc.native_points.n && !seen; j++) {
                seen = g_xc.native_points.v[j].node == p->points[k].node;
            }
            if (!seen) {
                xc_fail("native: %s: resume point #%u (%u:%u) has no state",
                        xc_name(p), p->points[k].ordinal,
                        p->points[k].node->line, p->points[k].node->col);
                return;
            }
        }
    }
}

static void
xc_sites(bool vm_ok, bool native_ok)
{
    for (size_t i = 0; i < g_xc.sites.n; i++) {
        const xsite_t *s = &g_xc.sites.v[i];
        bool vm = s->backend == VELO_LANG_GEN_REC_VM;
        if ((vm && !vm_ok) || (!vm && !native_ok)) {
            continue;
        }
        const velo_lang_gen_plan_t *p = xc_plan(s->decl);
        const velo_lang_gen_site_t *st =
            p != NULL ? velo_lang_gen_plan_site(p, s->node) : NULL;
        if (st == NULL) {
            xc_fail("%s: %s places an instance at %u:%u the plan has no site "
                    "for",
                    xc_name(p), vm ? "VM" : "native", s->node->line,
                    s->node->col);
            return;
        }
        velo_lang_gen_storage_t want =
            vm ? st->vm : (s->eager ? VELO_LANG_GEN_STORAGE_STACK : st->native);
        if (s->storage != want) {
            xc_fail("%s: %s places the instance at %u:%u in %s, the plan "
                    "says %s",
                    xc_name(p), vm ? "VM" : "native", s->node->line,
                    s->node->col, velo_lang_gen_storage_id(s->storage),
                    velo_lang_gen_storage_id(want));
            return;
        }
        if (vm) {
            g_xc.stats.vm_sites++;
        } else {
            g_xc.stats.native_sites++;
        }
    }
    /* The VM compiles every body: every site is placed. */
    for (size_t i = 0; vm_ok && i < g_xc.plans.n; i++) {
        const velo_lang_gen_plan_t *p = g_xc.plans.v[i];
        for (size_t k = 0; k < p->n_sites; k++) {
            bool seen = false;
            for (size_t j = 0; j < g_xc.sites.n && !seen; j++) {
                seen = g_xc.sites.v[j].backend == VELO_LANG_GEN_REC_VM &&
                       g_xc.sites.v[j].node == p->sites[k].node;
            }
            if (!seen) {
                xc_fail("VM: %s: the plan's site at %u:%u was never placed",
                        xc_name(p), p->sites[k].node->line,
                        p->sites[k].node->col);
                return;
            }
        }
    }
}

/* --------------------------------------------------------- the API --- */

static bool
xc_is_template(const velo_ast_node_t *d)
{
    return d->c != NULL && d->c->items.count > 0;
}

static void
xc_add_plan(const char *what, const velo_ast_node_t *prog,
            const velo_ast_node_t *d)
{
    velo_lang_gen_plan_t *p = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS,
                                  velo_lang_gen_plan_create(prog, d, &p), what);
    if (p->is_generator || p->n_sites > 0) {
        XC_PUSH(g_xc.plans, p);
    } else {
        velo_lang_gen_plan_destroy(p);
    }
}

static void
xc_clear(void)
{
    for (size_t i = 0; i < g_xc.plans.n; i++) {
        velo_lang_gen_plan_destroy(g_xc.plans.v[i]);
    }
    for (size_t i = 0; i < g_xc.vm_pending.n; i++) {
        free((void *)g_xc.vm_pending.v[i].loops);
    }
    for (size_t i = 0; i < g_xc.native_points.n; i++) {
        free((void *)g_xc.native_points.v[i].loops);
    }
    for (size_t i = 0; i < g_xc.persists.n; i++) {
        free(g_xc.persists.v[i].name);
    }
    for (size_t i = 0; i < g_xc.rereads.n; i++) {
        free(g_xc.rereads.v[i].name);
    }
    g_xc.rereads.n = 0;
    g_xc.reread_loops.n = 0;
    g_xc.plans.n = 0;
    g_xc.vm_pending.n = 0;
    g_xc.native_points.n = 0;
    g_xc.sites.n = 0;
    g_xc.persists.n = 0;
    g_xc.hidden.n = 0;
    g_xc.chunked.n = 0;
    g_xc.failures = 0;
    g_xc.first[0] = '\0';
}

void
gen_xcheck_begin(const char *what, const velo_ast_node_t *prog)
{
    xc_clear();
    g_xc.what = what;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
            !xc_is_template(d)) {
            xc_add_plan(what, prog, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL && !xc_is_template(d)) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (m->kind == VELO_AST_TASK_DECL && m->b != NULL) {
                    xc_add_plan(what, prog, m);
                }
            }
        }
    }
    static const velo_lang_gen_rec_sink_t sink = {.note = xc_note, .ctx = NULL};
    velo_lang_gen_rec_install(&sink);
}

void
gen_xcheck_end(const char *what, bool vm_ok, bool native_ok)
{
    velo_lang_gen_rec_install(NULL);
    g_xc.what = what;
    if (vm_ok) {
        /* Every generator the VM compiled was cross-checked at its chunk;
         * one with a plan and no chunk means the note went missing. */
        for (size_t i = 0; i < g_xc.plans.n; i++) {
            const velo_lang_gen_plan_t *p = g_xc.plans.v[i];
            if (p->is_generator && !xc_chunked(p->decl)) {
                xc_fail("VM: %s: no generator chunk was noted", xc_name(p));
                break;
            }
        }
    }
    if (native_ok) {
        xc_native_points();
    }
    xc_sites(vm_ok, native_ok);
    size_t failures = g_xc.failures;
    char msg[sizeof g_xc.first];
    memcpy(msg, g_xc.first, sizeof msg);
    xc_clear();
    if (failures > 0) {
        TEST_FAIL_MESSAGE(msg);
    }
}

const gen_xcheck_stats_t *
gen_xcheck_stats(void)
{
    return &g_xc.stats;
}

void
gen_xcheck_fini(void)
{
    xc_clear();
    free((void *)g_xc.plans.v);
    free(g_xc.vm_pending.v);
    free(g_xc.native_points.v);
    free(g_xc.sites.v);
    free(g_xc.persists.v);
    free(g_xc.hidden.v);
    free(g_xc.rereads.v);
    free((void *)g_xc.reread_loops.v);
    free((void *)g_xc.chunked.v);
    memset(&g_xc, 0, sizeof g_xc);
}
