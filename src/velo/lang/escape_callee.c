/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_callee.c
 * @brief The escape predicate's callee-frame walk: a user callee's body
 *        walked as a frame whose parameters carry the call's classes, and
 *        the fixpoint a recursive group is walked to (escape.c's file
 *        comment has the discipline).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_bind.h" /* velo_bind_result_t */
#include "velo/lang/escape.h"
#include "velo/lang/escape_internal.h"

typedef struct callee_ctx {
    ctx_t *c;
    const cls_t *pcls;
    size_t npcls;
    uint16_t lldest;   /* the call's destinations (escape_call_lldest) */
    const char *crecv; /* the frame's carried receiver (frame_t), or NULL */
    uint32_t crecv_len;
    int crecv_param;
    int32_t crecv_path[VELO_LANG_CARRY_PATH_MAX];
    unsigned crecv_npath;
} callee_ctx_t;

/* One walk of callee @p fr->decl's body as a frame whose parameters carry
 * @p fr->pcls; a recursive call into it that they do not cover joins its
 * classes into @p fr->want (escape_walk_callee). @p fr is the frame's record,
 * and holds it as the walk left it on return. */
static bool
callee_round(ctx_t *c, const velo_ast_node_t **seen, int nseen, active_t *fr)
{
    const velo_ast_node_t *d = fr->decl;
    const cls_t *pcls = fr->pcls;
    size_t npcls = fr->npcls;
    if (c->budget == 0) {
        return escape_refuse(c, NULL, VELO_LANG_ESCAPE_BUDGET, d);
    }
    c->budget--;
    /* The walk's own path, with the classes each callee frame was entered
     * with: a cycle back into one of them is judged against them
     * (escape_walk_callee). The bound is defensive: the shared discipline caps
     * the path first. */
    if (c->nactive >= VELO_LANG_ESCAPE_MAX_DEPTH + 1) {
        return escape_refuse(c, NULL, VELO_LANG_ESCAPE_CALLEE_DEPTH, d);
    }
    c->active[c->nactive++] = *fr;
    bind_memo_t memo = {0};
    frame_t nf = {.ctx = c,
                  .deep = c->deep,
                  .decl = d,
                  .memo = &memo,
                  .scope = false,
                  .seen = seen,
                  .nseen = nseen,
                  .lldest = escape_frame_lldest(d, fr->lldest),
                  .crecv = fr->crecv,
                  .crecv_len = fr->crecv_len,
                  .crecv_param = fr->crecv_param,
                  .crecv_npath = fr->crecv_npath};
    memcpy(nf.crecv_path, fr->crecv_path, sizeof nf.crecv_path);
    bool ok = true;
    for (size_t i = 0; ok && i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        cls_t pc = i < npcls ? pcls[i] : CLS_MIXED;
        ok = escape_nm_add(&nf, p->text, p->text_len, true, pc);
    }
    ok = ok && escape_collect_binders(&nf, d->b, true);
    bool r;
    if (!ok) {
        r = escape_refuse(c, &nf, VELO_LANG_ESCAPE_OOM, d);
    } else {
        escape_fix_classes(c, &nf, d->b);
        r = escape_chk_block(c, &nf, d->b);
    }
    free(nf.names);
    *fr = c->active[c->nactive - 1];
    c->nactive--;
    return r;
}

/* A recursive group whose calls widen the classes a frame was entered with
 * is walked to a FIXPOINT: each round enters the frame with the join of the
 * classes every call into it brought, until no call brings a new bit. The
 * last round covers every call of the group, so cycle_covered's induction
 * holds for it; a refusal in any round stands, and a group still widening
 * after ESCAPE_CYCLE_ROUNDS rounds is refused. */
static bool
callee_body(void *vctx, const velo_ast_node_t *d, const velo_ast_node_t **seen,
            int nseen)
{
    callee_ctx_t *cc = vctx;
    ctx_t *c = cc->c;
    size_t n = cc->npcls;
    cls_t *cur = calloc(2 * n + 1, sizeof *cur);
    if (cur == NULL) {
        return escape_refuse(c, NULL, VELO_LANG_ESCAPE_OOM, d);
    }
    cls_t *want = cur + n;
    for (size_t i = 0; i < n; i++) {
        cur[i] = cc->pcls[i];
    }
    bool r = false;
    for (int round = 0;; round++) {
        memcpy(want, cur, n * sizeof *cur);
        active_t last = {.decl = d,
                         .pcls = cur,
                         .npcls = n,
                         .want = want,
                         .lldest = cc->lldest,
                         .crecv = cc->crecv,
                         .crecv_len = cc->crecv_len,
                         .crecv_param = cc->crecv_param,
                         .crecv_npath = cc->crecv_npath};
        memcpy(last.crecv_path, cc->crecv_path, sizeof last.crecv_path);
        r = callee_round(c, seen, nseen, &last);
        if (r) {
            break;
        }
        bool widened = false;
        for (size_t i = 0; i < n; i++) {
            widened = widened || (want[i] & ~cur[i]) != 0;
            cur[i] |= want[i];
        }
        if (!widened) {
            break;
        }
        if (round + 1 >= ESCAPE_CYCLE_ROUNDS) {
            frame_t in = {.ctx = c, .decl = last.want_in};
            r = escape_refuse(c, last.want_in != NULL ? &in : NULL,
                              VELO_LANG_ESCAPE_CALLEE_CYCLE,
                              last.want_at != NULL ? last.want_at : d);
            break;
        }
    }
    free(cur);
    return r;
}

/* Does open frame @p a bind the carried receiver call @p cc brings? */
static bool
same_crecv(const active_t *a, const callee_ctx_t *cc)
{
    if (a->crecv_len != cc->crecv_len) {
        return false;
    }
    if (a->crecv_len == 0) {
        return true;
    }
    return a->crecv != NULL && cc->crecv != NULL &&
           a->crecv_param == cc->crecv_param &&
           memcmp(a->crecv, cc->crecv, a->crecv_len) == 0 &&
           a->crecv_npath == cc->crecv_npath &&
           memcmp(a->crecv_path, cc->crecv_path,
                  a->crecv_npath * sizeof a->crecv_path[0]) == 0;
}

/* A call that cycles back into callee @p d, which the walk is still inside:
 * admitted when the frame it is on was entered with classes that cover the
 * call's (@p pcls, @p npcls) bit for bit. A class stands for the values it
 * admits (class 0, no pool pointer, is admitted by every class), so a frame
 * judged for the open frame's classes is judged for every value a call with
 * a subset of their bits can bring: on any run the recursion's deepest
 * activation is safe and, by induction on the depth, so is each one above
 * it. A loop scope's own task is not on the path: a call back into it is
 * walked as an ordinary callee frame (scope_walk). A CALL scope's root is a
 * frame entered with OUTER arguments (call_walk). */
static bool
cycle_covered(const ctx_t *c, const velo_ast_node_t *d, const cls_t *pcls,
              size_t npcls, uint16_t lldest, const callee_ctx_t *cc)
{
    for (size_t i = c->nactive; i-- > 0;) {
        const active_t *a = &c->active[i];
        if (a->decl != d) {
            continue;
        }
        /* a destination the frame was judged with and the call does not
         * name would keep the call's stores in its own region */
        if (a->npcls != npcls || (a->lldest & ~lldest) != 0 ||
            !same_crecv(a, cc)) {
            return false;
        }
        /* REACH counts only in DEEP mode */
        cls_t mask = c->deep ? (CLS_MIXED | CLS_REACH) : CLS_MIXED;
        for (size_t k = 0; k < npcls; k++) {
            if ((pcls[k] & mask & ~a->pcls[k]) != 0) {
                return false;
            }
        }
        return true;
    }
    return false;
}

/* A recursive call into open callee frame @p d that the frame's classes do
 * not cover: join the call's classes into the frame's next round
 * (callee_body). False when the frame is walked only once. */
static bool
cycle_widen(ctx_t *c, const frame_t *f, const velo_ast_node_t *d,
            const cls_t *pcls, size_t npcls, uint16_t lldest,
            const callee_ctx_t *cc, const velo_ast_node_t *call)
{
    for (size_t i = c->nactive; i-- > 0;) {
        active_t *a = &c->active[i];
        if (a->decl != d) {
            continue;
        }
        if (a->want == NULL || a->npcls != npcls ||
            (a->lldest & ~lldest) != 0 || !same_crecv(a, cc)) {
            return false;
        }
        cls_t mask = c->deep ? (CLS_MIXED | CLS_REACH) : CLS_MIXED;
        for (size_t k = 0; k < npcls; k++) {
            a->want[k] |= pcls[k] & mask;
        }
        if (a->want_at == NULL) {
            a->want_at = call;
            a->want_in = f->decl;
        }
        return true;
    }
    return false;
}

/* Into @p own (a copy of @p pcls), MIXED|REACH for each parameter of the
 * call @p call into @p d whose argument names a carried root or a leading
 * part of a carried path (escape_names_carried_root) but that the frame
 * does not bind as its carried receiver (@p crecv_param): the field the
 * parameter reaches is the pass's value, which no frame models as carried
 * there (as call_returns_cls does for a returns frame). Only a call
 * velo_lang_ll_call_args resolves can bind one: field_use_visit refuses a
 * carried root or path handed to any other. */
static void
uncarried_params_mixed(ctx_t *c, const frame_t *f, const velo_ast_node_t *call,
                       const velo_ast_node_t *d, int crecv_param,
                       const cls_t *pcls, size_t npcls, cls_t *own)
{
    memcpy(own, pcls, npcls * sizeof own[0]);
    const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX];
    if (c->ncfields == 0 || call == NULL || call->kind != VELO_AST_CALL ||
        velo_lang_ll_call_args(call, args) != d) {
        return;
    }
    for (size_t j = 0; j < npcls && j < VELO_LANG_LL_DEST_MAX; j++) {
        if ((int)j != crecv_param && args[j] != NULL &&
            escape_names_carried_root(c, f, args[j])) {
            own[j] = CLS_MIXED | CLS_REACH;
        }
    }
}

/* Walk user callee @p d's body as a callee frame whose parameters carry
 * @p pcls, under the shared interprocedural discipline. */
bool
escape_walk_callee(ctx_t *c, frame_t *f, const velo_ast_node_t *call,
                   const velo_ast_node_t *d, const cls_t *pcls, size_t npcls,
                   uint16_t lldest)
{
    callee_ctx_t cc = {.c = c, .pcls = pcls, .npcls = npcls, .lldest = lldest};
    escape_carry_recv(c, f, call, d, &cc.crecv, &cc.crecv_len, &cc.crecv_param,
                      cc.crecv_path, &cc.crecv_npath);
    cls_t own[VELO_AST_BIND_MAX + 3];
    if (npcls > sizeof own / sizeof own[0]) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, call);
    }
    uncarried_params_mixed(c, f, call, d, cc.crecv_param, pcls, npcls, own);
    cc.pcls = own;
    pcls = own;
    bool escapes = false;
    switch (velo_lang_escape_callee_visit(d, f->seen, f->nseen, callee_body,
                                          &cc, &escapes)) {
    case VELO_LANG_CALLEE_WALKED:
        return escapes;
    case VELO_LANG_CALLEE_TRUSTED:
    case VELO_LANG_CALLEE_EXTERN:
        return false; /* body-less: the caller judged the arguments */
    case VELO_LANG_CALLEE_UNRESOLVED:
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, call);
    case VELO_LANG_CALLEE_CYCLE:
        if (cycle_covered(c, d, pcls, npcls, lldest, &cc) ||
            cycle_widen(c, f, d, pcls, npcls, lldest, &cc, call)) {
            return false;
        }
        return escape_refuse(c, f, VELO_LANG_ESCAPE_CALLEE_CYCLE, call);
    case VELO_LANG_CALLEE_DEPTH:
        return escape_refuse(c, f, VELO_LANG_ESCAPE_CALLEE_DEPTH, call);
    }
    return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, call);
}

/* @ref escape_call_param_cls (escape_internal.h). */
size_t
escape_call_param_cls(ctx_t *c, const frame_t *f, const velo_ast_node_t *n,
                      const velo_ast_node_t *d, const velo_ast_node_t *recv,
                      const velo_bind_result_t *res, cls_t *pcls)
{
    bool spawn = escape_call_hides_spawn(c, n);
    size_t np = 0;
    if (recv != NULL) {
        pcls[np] = escape_ecls(f, recv);
        if (spawn && velo_lang_hidden_spawn_binds_fresh(d, np)) {
            pcls[np] |= CLS_FRESH;
        }
        np++;
    }
    for (int i = 0; i < res->nfixed; i++) {
        const velo_ast_node_t *a = res->fixed[i];
        if (a != NULL && a->kind == VELO_AST_KWARG) {
            a = a->a;
        }
        if (a == NULL) {
            pcls[np] = 0; /* an out parameter */
        } else if (res->fixed_src[i] < 0) {
            /* a default, judged in the callee's own scope (chk_defaults) */
            frame_t df = {.ctx = c,
                          .deep = c->deep,
                          .decl = d,
                          .scope = false,
                          .seen = f->seen,
                          .nseen = f->nseen};
            pcls[np] = escape_ecls(&df, a);
            free(df.names);
        } else {
            pcls[np] = escape_ecls(f, a);
        }
        if (spawn && velo_lang_hidden_spawn_binds_fresh(d, np)) {
            pcls[np] |= CLS_FRESH;
        }
        np++;
    }
    /* The packed list / dict is minted per call; its elements are the
     * extra arguments, whose interiors may reach outer storage. */
    if (res->vararg_param != NULL) {
        pcls[np++] = CLS_FRESH | CLS_REACH;
    }
    if (res->kwargs_param != NULL) {
        pcls[np++] = CLS_FRESH | CLS_REACH;
    }
    return np;
}
