/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_par.c
 * @brief Checker: an eligible Array comprehension over a `range` becomes a
 *        call of a synthesized chunk task (docs/auto-parallel-design.md
 *        section 5.2).
 *
 * `r: Array[F] = [E for v in range(a, b, s)]` keeps AP1's pre-sized buffer
 * and replaces the fill loop with
 *
 *     <chunk>(<buf>, 0, <cnt>, <a>, <s>, <captures>)     # CALL.par_fill
 *
 *     task <chunk>(mut <out>: Array[F], <lo>: int, <hi>: int, <a0>: int,
 *                  <s0>: int, <captures>):
 *         for <j> in range(<lo>, <hi>):
 *             v = <a0> + <j> * <s0>
 *             <out>[<j>] = E
 *
 * Both backends compile the chunk task as any task; the call runs through
 * velo_par_fill (velo/lang/par_fill.h), which calls it once over the whole
 * range on one core and splits the range across cores otherwise.
 *
 * WHICH SITES. Eligibility (velo/lang/par_verdict.h) reads `touches`, which
 * needs a fully checked tree, and the rewrite happens inside the check. So
 * the driver (typecheck.c) checks a throwaway copy first and carries the
 * verdict of each Array binding into SEEDS keyed by the binding's module and
 * position; a binding a generic clones is eligible only when every instance
 * is. The real check rewrites a binding its seed names. A copy is taken only
 * when some binding has the shape (tc_par_candidates).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/builtin_names.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/par_verdict.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_decl.h" /* build_task_sig */
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

/* ---- Seeds ---------------------------------------------------------- */

static bool
par_seed_add(tc_par_seeds_t *s, const tc_par_seed_t *seed)
{
    for (size_t i = 0; i < s->n; i++) {
        tc_par_seed_t *e = &s->items[i];
        if (e->mod_id == seed->mod_id && e->line == seed->line &&
            e->col == seed->col && e->fill == seed->fill) {
            e->eligible =
                e->eligible && seed->eligible && e->elem == seed->elem;
            return true;
        }
    }
    if (s->n == s->cap) {
        size_t cap = s->cap == 0 ? 8 : s->cap * 2;
        tc_par_seed_t *g = realloc(s->items, cap * sizeof *g);
        if (g == NULL) {
            return false;
        }
        s->items = g;
        s->cap = cap;
    }
    s->items[s->n++] = *seed;
    return true;
}

typedef struct {
    tc_par_seeds_t *seeds;
    bool oom;
} par_collect_t;

static void
par_collect_site(void *ctx, const velo_ast_node_t *site, uint16_t mod_id,
                 bool fill, bool eligible)
{
    par_collect_t *c = ctx;
    tc_par_seed_t seed = {.mod_id = mod_id,
                          .line = site->line,
                          .col = site->col,
                          .eligible = eligible,
                          .fill = fill,
                          .elem = VELO_LT_NONE};
    if (!fill) {
        /* A List comprehension: its element's kind types the List the
         * rewrite pre-sizes (int, float or bool: a zero to fill it with). */
        const velo_lang_type_t *et = site->a != NULL ? site->a->rtype : NULL;
        seed.elem = et != NULL ? et->kind : VELO_LT_NONE;
        seed.eligible = eligible && (seed.elem == VELO_LT_INT ||
                                     seed.elem == VELO_LT_FLOAT ||
                                     seed.elem == VELO_LT_BOOL);
    }
    if (!par_seed_add(c->seeds, &seed)) {
        c->oom = true;
    }
}

bool
tc_par_seeds_collect(tc_par_seeds_t *seeds, const velo_ast_node_t *program)
{
    par_collect_t c = {.seeds = seeds, .oom = false};
    if (!velo_lang_par_sites(program, par_collect_site, &c)) {
        return false;
    }
    return !c.oom;
}

void
tc_par_seeds_destroy(tc_par_seeds_t *seeds)
{
    free(seeds->items);
    *seeds = (tc_par_seeds_t){0};
}

bool
tc_par_seed_eligible(const tc_t *tc, const velo_ast_node_t *st)
{
    const tc_par_seeds_t *s = tc->par_seeds;
    if (s == NULL) {
        return false;
    }
    for (size_t i = 0; i < s->n; i++) {
        const tc_par_seed_t *e = &s->items[i];
        if (e->fill && e->mod_id == tc->cur_mod && e->line == st->line &&
            e->col == st->col) {
            return e->eligible;
        }
    }
    return false;
}

bool
tc_par_seed_list(const tc_t *tc, const velo_ast_node_t *comp,
                 velo_lang_type_kind_t *elem)
{
    if (!par_elem_calls_task(comp)) {
        return false;
    }
    const tc_par_seeds_t *s = tc->par_seeds;
    for (size_t i = 0; s != NULL && i < s->n; i++) {
        const tc_par_seed_t *e = &s->items[i];
        if (!e->fill && e->mod_id == tc->cur_mod && e->line == comp->line &&
            e->col == comp->col) {
            *elem = e->elem;
            return e->eligible;
        }
    }
    return false;
}

bool
tc_par_check_pending(tc_t *tc)
{
    static const char pfx[] = "__par" VELO_MANGLE_JOINT_INTERNAL;
    const velo_ast_node_t *prog = tc->program;
    bool any = false;
    for (size_t i = 0; i < prog->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || !d->derived || d->rtype != NULL ||
            d->text_len <= sizeof pfx - 1 ||
            memcmp(d->text, pfx, sizeof pfx - 1) != 0) {
            continue;
        }
        const tc_sig_t *sig = sig_lookup(tc, d->text, d->text_len);
        if (sig != NULL) {
            check_task(tc, d, sig);
            any = true;
        }
    }
    return any;
}

/* ---- Candidates ----------------------------------------------------- */

static velo_ast_visit_t
par_task_call_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind != VELO_AST_CALL || n->a == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    const velo_ast_node_t *callee = n->a;
    while (callee->kind == VELO_AST_INDEX && callee->a != NULL) {
        callee = callee->a; /* `Array[F32](n)`: the generic builtin */
    }
    if ((callee->kind == VELO_AST_IDENT || callee->kind == VELO_AST_ATTR) &&
        velo_lang_is_builtin_name(callee->text, callee->text_len)) {
        return VELO_AST_VISIT_DESCEND;
    }
    return VELO_AST_VISIT_STOP;
}

bool
par_elem_calls_task(const velo_ast_node_t *comp)
{
    return velo_ast_visit(comp->a, par_task_call_visit, NULL);
}

/* Can the List site @p st, of comprehension @p comp, be filled in place? An
 * element that calls no task never is (par_elem_calls_task), nor a binding
 * annotated with a List of anything but int, float or bool. */
static bool
par_list_candidate(const velo_ast_node_t *st, const velo_ast_node_t *comp)
{
    if (!par_elem_calls_task(comp)) {
        return false;
    }
    if (st->kind != VELO_AST_LET || st->a == NULL) {
        return true;
    }
    const velo_ast_node_t *et = st->a->items.items[0];
    if (et->kind != VELO_AST_TYPE || et->a != NULL || et->items.count != 0) {
        return false;
    }
    static const char *const kinds[] = {"int", "float", "bool"};
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        if (et->text_len == strlen(kinds[i]) &&
            memcmp(et->text, kinds[i], et->text_len) == 0) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
par_candidate_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    const velo_ast_node_t *comp = acomp_list_shape(n);
    return acomp_let_shape(n) || (comp != NULL && par_list_candidate(n, comp))
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
tc_par_candidates(const velo_ast_node_t *program)
{
    return velo_ast_visit(program, par_candidate_visit, NULL);
}

/* ---- The rewrite ---------------------------------------------------- */

/* Shared with a helper thread: a scalar copied in, or a rank-1 Array or a
 * List of scalars read by pointer (docs/auto-parallel-design.md section
 * 5.4). Nothing writes it while the job runs: the element touches nothing.
 * typecheck_par_verdict.c's reads_visit keeps the same rule. */
bool
par_type_shared(const type_t *ty)
{
    if (ty->kind == TY_LIST) {
        const type_t *e = ty->elem;
        return e != NULL &&
               (e->kind == TY_INT || e->kind == TY_FLOAT || e->kind == TY_BOOL);
    }
    return ty->kind == TY_INT || ty->kind == TY_FLOAT || ty->kind == TY_BOOL ||
           (ty->kind == TY_ARRAY && ty->ndim == 1);
}

static velo_ast_visit_t
par_comp_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_COMPREHENSION ? VELO_AST_VISIT_STOP
                                             : VELO_AST_VISIT_DESCEND;
}

bool
par_elem_has_comprehension(const velo_ast_node_t *comp)
{
    return velo_ast_visit(comp->a, par_comp_visit, NULL);
}

/* The captures of @p comp's element at statement @p st: what it reads of
 * the enclosing scope. The loop shell gives collect_pfor_captures the
 * comprehension's variable (skipped) and the element as the body it scans.
 * false when one is not shared or there are too many. */
static bool
par_captures(tc_t *tc, const velo_ast_node_t *st, const velo_ast_node_t *comp,
             velo_ast_node_t *shell, pfor_captures_t *caps)
{
    *shell = (velo_ast_node_t){0};
    shell->kind = VELO_AST_FOR;
    shell->text = comp->text;
    shell->text_len = comp->text_len;
    shell->c = comp->a;
    shell->line = st->line;
    shell->col = st->col;
    collect_pfor_captures(tc, shell, caps);
    if (caps->bad_name != NULL || caps->overflow) {
        return false;
    }
    for (int i = 0; i < caps->count; i++) {
        if (!par_type_shared(&caps->items[i].ty)) {
            return false;
        }
    }
    return true;
}

bool
par_captures_shared(tc_t *tc, const velo_ast_node_t *st,
                    const velo_ast_node_t *comp)
{
    velo_ast_node_t shell;
    pfor_captures_t caps;
    return par_captures(tc, st, comp, &shell, &caps);
}

static const char *
par_mint(tc_t *tc, const char *prefix, unsigned seq, uint32_t *len)
{
    char buf[48];
    int n = snprintf(buf, sizeof buf, "%s" VELO_MANGLE_JOINT_INTERNAL "%u",
                     prefix, seq);
    if (n <= 0 || (size_t)n >= sizeof buf) {
        return NULL;
    }
    *len = (uint32_t)n;
    return velo_ast_own_text((velo_ast_node_t *)tc->program, buf, (size_t)n);
}

/* An `int` (or @p type, consumed) parameter named @p name. */
static velo_ast_node_t *
par_param(const velo_ast_node_t *at, const char *name, uint32_t len,
          velo_ast_node_t *type, bool is_mut)
{
    if (type == NULL) {
        type = derive_named(VELO_AST_TYPE, at, "int", 3);
    }
    velo_ast_node_t *p = derive_named(VELO_AST_PARAM, at, name, len);
    if (p == NULL || type == NULL) {
        velo_ast_free(p);
        velo_ast_free(type);
        return NULL;
    }
    p->aux = VELO_AST_PARAM_NORMAL;
    p->flag = is_mut;
    p->a = type;
    return p;
}

/* The chunk body: `for <j> in range(<lo>, <hi>): v = <a0> + <j> * <s0>;
 * <out>[<j>] = E`, or `v = <src>[<j>]` over a container (@p src non-NULL),
 * consuming @p elem (freed on failure). */
static velo_ast_node_t *
par_chunk_body(const velo_ast_node_t *at, velo_ast_node_t *elem, const char *v,
               uint32_t v_len, const char *const nm[6], const uint32_t nl[6],
               const char *src, uint32_t src_len)
{
    enum { OUT, LO, HI, A0, S0, J };
    velo_ast_node_t *iter =
        derive_builtin_call(at, "range", 5, derive_ident(at, nm[LO], nl[LO]));
    velo_ast_node_t *hi = derive_ident(at, nm[HI], nl[HI]);
    if (iter == NULL || hi == NULL || !ast_items_append(&iter->items, hi)) {
        velo_ast_free(iter);
        velo_ast_free(hi);
        velo_ast_free(elem);
        return NULL;
    }
    velo_ast_node_t *at_j =
        src != NULL
            ? derive_index(at, derive_ident(at, src, src_len),
                           derive_ident(at, nm[J], nl[J]))
            : derive_bin(at, VELO_TOK_PLUS, derive_ident(at, nm[A0], nl[A0]),
                         derive_bin(at, VELO_TOK_STAR,
                                    derive_ident(at, nm[J], nl[J]),
                                    derive_ident(at, nm[S0], nl[S0])));
    velo_ast_node_t *index =
        derive_assign(at, derive_ident(at, v, v_len), at_j);
    velo_ast_node_t *store =
        derive_assign(at,
                      derive_index(at, derive_ident(at, nm[OUT], nl[OUT]),
                                   derive_ident(at, nm[J], nl[J])),
                      elem);
    velo_ast_node_t *loop_body = derive_node(VELO_AST_BLOCK, at);
    velo_ast_node_t *loop = derive_node(VELO_AST_FOR, at);
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
    if (index == NULL || store == NULL || loop_body == NULL || loop == NULL ||
        body == NULL) {
        velo_ast_free(iter);
        velo_ast_free(index);
        velo_ast_free(store);
        velo_ast_free(loop_body);
        velo_ast_free(loop);
        velo_ast_free(body);
        return NULL;
    }
    loop->text = nm[J];
    loop->text_len = nl[J];
    loop->b = iter;
    loop->c = loop_body;
    if (!derive_stmt(loop_body, index)) { /* frees index */
        velo_ast_free(store);
        velo_ast_free(loop);
        velo_ast_free(body);
        return NULL;
    }
    if (!derive_stmt(loop_body, store)) {
        velo_ast_free(loop);
        velo_ast_free(body);
        return NULL;
    }
    if (!derive_stmt(body, loop)) {
        velo_ast_free(body);
        return NULL;
    }
    return body;
}

/* Append the chunk task to the program and sign it. false on OOM
 * (tc_fail'd) or a failed signature (diagnostic set). */
static bool
par_finish_task(tc_t *tc, const velo_ast_node_t *at, velo_ast_node_t *task)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    if (!program_append(tc, prog, task)) {
        velo_ast_free(task);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return false;
    }
    /* Owned by the expansion pool (the merged program is freed shallowly);
     * a failed own() under OOM leaks only on that path, as the parallel-for
     * desugar's task does. */
    if (velo_ast_own(prog, task)) {
        task->prog_owned = true;
    }
    return build_task_sig(tc, task) >= 0;
}

velo_ast_node_t *
par_fill_call(tc_t *tc, const velo_ast_node_t *st, velo_ast_node_t *comp,
              const par_fill_t *f, unsigned seq)
{
    velo_ast_node_t shell;
    pfor_captures_t caps;
    if (!par_captures(tc, st, comp, &shell, &caps) ||
        (f->src != NULL && !par_type_shared(&f->src_ty))) {
        return NULL;
    }

    static const char *const pfx[6] = {"parout", "parlo", "parhi",
                                       "para",   "pars",  "parj"};
    const char *nm[6];
    uint32_t nl[6];
    for (int i = 0; i < 6; i++) {
        nm[i] = par_mint(tc, pfx[i], seq, &nl[i]);
        if (nm[i] == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
            return NULL;
        }
    }
    uint32_t name_len = 0;
    const char *name = par_mint(tc, "__par", seq, &name_len);
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    static const char doc[] = "\"\"\"Synthesized by the parallel comprehension "
                              "rewrite (docs/auto-parallel-design.md "
                              "section 5.2).\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    if (name == NULL || doc_lex == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        return NULL;
    }

    velo_ast_node_t *task =
        derive_named(VELO_AST_TASK_DECL, st, name, name_len);
    velo_ast_node_t *rettype = derive_named(VELO_AST_TYPE, st, "None", 4);
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, st);
    velo_ast_node_t *callee = derive_ident(st, name, name_len);
    if (task == NULL || rettype == NULL || call == NULL || callee == NULL) {
        velo_ast_free(task);
        velo_ast_free(rettype);
        velo_ast_free(call);
        velo_ast_free(callee);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        return NULL;
    }
    task->a = rettype;
    task->doc = doc_lex;
    task->doc_len = (uint32_t)(sizeof(doc) - 1);
    task->derived = true;
    task->mod_id = tc->cur_mod;
    call->a = callee;
    call->par_fill = true;

    /* Parameters and the matching arguments, in order: the result, the
     * range of indices, then the range's start and step or the container. */
    bool ok = true;
    const bool range = f->src == NULL;
    const int nfixed = range ? 5 : 4;
    velo_ast_node_t *params[5] = {
        par_param(st, nm[0], nl[0], velo_ast_clone(f->out_type), true),
        par_param(st, nm[1], nl[1], NULL, false),
        par_param(st, nm[2], nl[2], NULL, false),
        range
            ? par_param(st, nm[3], nl[3], NULL, false)
            : par_param(st, f->src, f->src_len,
                        pfor_capture_type_node(tc, &shell, &f->src_ty), false),
        range ? par_param(st, nm[4], nl[4], NULL, false) : NULL};
    velo_ast_node_t *args[5] = {
        derive_ident(st, f->buf, f->buf_len), derive_int(tc, st, 0),
        derive_ident(st, f->cnt, f->cnt_len),
        !range             ? derive_ident(st, f->src, f->src_len)
        : f->start != NULL ? derive_ident(st, f->start, f->start_len)
                           : derive_int(tc, st, 0),
        !range            ? NULL
        : f->step != NULL ? derive_ident(st, f->step, f->step_len)
                          : derive_int(tc, st, 1)};
    for (int i = 0; i < nfixed; i++) {
        if (params[i] == NULL || !ast_items_append(&task->items, params[i])) {
            velo_ast_free(params[i]);
            ok = false;
        }
        if (args[i] == NULL || !ast_items_append(&call->items, args[i])) {
            velo_ast_free(args[i]);
            ok = false;
        }
    }
    for (int i = 0; ok && i < caps.count; i++) {
        const pfor_capture_t *cap = &caps.items[i];
        if (!range && cap->len == f->src_len &&
            memcmp(cap->name, f->src, cap->len) == 0) {
            continue; /* the element reads the container: its parameter */
        }
        velo_ast_node_t *p =
            par_param(st, cap->name, cap->len,
                      pfor_capture_type_node(tc, &shell, &cap->ty), false);
        velo_ast_node_t *a = derive_ident(st, cap->name, cap->len);
        if (p == NULL || !ast_items_append(&task->items, p)) {
            velo_ast_free(p);
            ok = false;
        }
        if (a == NULL || !ast_items_append(&call->items, a)) {
            velo_ast_free(a);
            ok = false;
        }
    }
    velo_ast_node_t *elem = comp->a;
    comp->a = NULL;
    task->b = ok ? par_chunk_body(st, elem, comp->text, comp->text_len, nm, nl,
                                  f->src, f->src_len)
                 : NULL;
    if (!ok) {
        velo_ast_free(elem);
    }
    if (task->b == NULL) {
        velo_ast_free(task);
        velo_ast_free(call);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        return NULL;
    }
    if (!par_finish_task(tc, st, task)) {
        velo_ast_free(call);
        return NULL;
    }
    return call;
}
