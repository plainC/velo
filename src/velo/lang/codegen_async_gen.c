/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's native lazy GENERATORS (split from codegen_async.c;
 * the family's overview is codegen_async.c's header, the cross-file seam
 * codegen_async_internal.h): the delegation / lazy-site census, the
 * generator naming and parameter fill, and the generator struct + step function
 * emission (emit_native_gen_machinery, with its emit_gen_branch walker). */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (generator names) */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/exit_plan.h" /* the step walker's exits */
#include "velo/lang/gen_plan.h"  /* the gen plan (S2) + S1 recorder */
#include "velo/lang/gen_trace.h" /* --trace-gen's mint mode */
#include "velo/lang/mangle.h"    /* VELO_MANGLE_JOINT_INTERNAL */

/* ============ Native lazy generators: struct + step emission ============ */
/*
 * A lazily-pulled generator lowers to a STEP MACHINE: a state struct (params
 * + persisted locals + the resume state + one instance pointer per
 * delegation site) and `static bool velo_gen_<g>___I___step(state*, arena, ...,
 * ELEM *out)` — true = yielded into *out, false = exhausted. The body gets
 * the same restore/persist + placeholder-dispatch transform an async task
 * gets (the f4f61b4 pattern: the case list is filled after the walk), its
 * states numbered by the gen plan's RESUME POINTS (gen_plan.h:
 * yield k of the plan's walk order is `case k`). The consumer's for-in
 * drives it inline; the plain velo_user_<g> COLLECTING function (the slice-1
 * velo__gen_acc form) keeps serving every non-for-in use — one body, two
 * emissions, both from the same AST by the same statement emitters.
 *
 * The construct set mirrors native_gen_for_ok's walker gate ARM FOR ARM
 * (codegen_gate_stmt.c): yield, if/elif/else, while, for-over-range,
 * for-over-generator (delegation, recursion via arena-allocated inner
 * instances), bare return, straight-line native. Gate and this emitter
 * drifting apart is the project's #1 trap — keep them side by side.
 */

#define VELO_GEN_MAX_LAZY 64
#define VELO_GEN_MAX_DSITES 32

/* A site collection's state: the sites found so far (a count one past the
 * cap marks the overflow, never a truncation -- a silent stop would emit
 * references to undeclared fields; cg_gen_sites_fit declines on it, the
 * emitter asserts and cg_fails). */
struct gen_sites {
    const velo_ast_node_t **sites;
    int *nsites;
    int cap;
    bool range; /* gen_collect_rsites, else gen_collect_dsites */
};

static void
gen_collect_sites_step(velo_ast_walk_t *w, const velo_ast_node_t *n,
                       uintptr_t tag, void *ctx)
{
    struct gen_sites *g = ctx;
    bool site = false;
    if (n->kind == VELO_AST_FOR && !n->flag) {
        bool lazy = native_gen_lazy_callee(n->b, NULL) != NULL;
        site = g->range ? !lazy && gen_subtree_has_yield(n) : lazy;
    }
    if (site) {
        if (*g->nsites == g->cap) {
            (*g->nsites)++; /* the overflow marker: cap + 1 */
            velo_ast_walk_stop(w);
            return;
        }
        g->sites[(*g->nsites)++] = n;
        /* the loop BODY may hold further sites */
        velo_ast_walk_push(w, n->c, tag);
        return;
    }
    velo_ast_walk_push_children(w, n, tag);
}

/* Collect every DELEGATION site (a lazy for-over-generator) in @p n, in the
 * fixed a/b/c/items walk order — the ONE enumeration both the struct
 * emission (field declaration) and the step walk (field use, matched by
 * node pointer) read, so the two cannot disagree. */
static void
gen_collect_dsites(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   const velo_ast_node_t **sites, int *nsites)
{
    (void)cg;
    (void)mod;
    struct gen_sites g = {sites, nsites, VELO_GEN_MAX_DSITES, false};
    if (n != NULL) {
        (void)velo_ast_walk(n, 0, gen_collect_sites_step, &g);
    }
}

static int
gen_dsite_index(const velo_ast_node_t **sites, int nsites,
                const velo_ast_node_t *site)
{
    for (int i = 0; i < nsites; i++) {
        if (sites[i] == site) {
            return i;
        }
    }
    return -1;
}

/* Collect every yield-bearing RANGE-for site — each gets a persisted
 * `velo__gstopN` field holding the stop bound evaluated ONCE at loop entry
 * (the coop-for's once-evaluated-temp contract; re-reading an expression
 * bound per iteration diverged from the VM's once-materialised range).
 * Same one-enumeration/pointer-match discipline as the delegation sites. */
static void
gen_collect_rsites(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   const velo_ast_node_t **sites, int *nsites)
{
    (void)cg;
    (void)mod;
    struct gen_sites g = {sites, nsites, VELO_GEN_MAX_DSITES, true};
    if (n != NULL) {
        (void)velo_ast_walk(n, 0, gen_collect_sites_step, &g);
    }
}

/* @ref cg_gen_sites_fit (codegen_gate_internal.h). */
bool
cg_gen_sites_fit(const velo_ast_node_t *gen)
{
    const velo_ast_node_t *sites[VELO_GEN_MAX_DSITES + 1];
    int ndsites = 0;
    int nrsites = 0;
    gen_collect_dsites(NULL, gen->mod_id, gen->b, sites, &ndsites);
    gen_collect_rsites(NULL, gen->mod_id, gen->b, sites, &nrsites);
    return ndsites <= VELO_GEN_MAX_DSITES && nrsites <= VELO_GEN_MAX_DSITES;
}

struct gen_lazy {
    const velo_ast_node_t **set;
    int *nset;
};

/* The walk's tag is the module the node was declared in. */
static void
gen_collect_lazy_step(velo_ast_walk_t *w, const velo_ast_node_t *n,
                      uintptr_t tag, void *ctx)
{
    struct gen_lazy *g = ctx;
    if (*g->nset > VELO_GEN_MAX_LAZY) {
        velo_ast_walk_stop(w);
        return;
    }
    if (n->kind == VELO_AST_FOR && !n->flag) {
        const velo_ast_node_t *d = native_gen_lazy_callee(n->b, NULL);
        if (d != NULL) {
            bool have = false;
            for (int i = 0; i < *g->nset; i++) {
                if (g->set[i] == d) {
                    have = true;
                    break;
                }
            }
            if (!have && *g->nset == VELO_GEN_MAX_LAZY) {
                (*g->nset)++; /* the overflow marker: cap + 1 */
                velo_ast_walk_stop(w);
                return;
            }
            if (!have) {
                g->set[(*g->nset)++] = d;
                velo_ast_walk_push(w, d->b, d->mod_id);
            }
        }
    }
    velo_ast_walk_push_children(w, n, tag);
}

/* The lazy-generator SET: every generator some for-in pulls lazily, plus —
 * through delegation — every generator those bodies pull. Deduplicated;
 * order = first-seen (deterministic from the program walk). */
static void
gen_collect_lazy_walk(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                      const velo_ast_node_t **set, int *nset)
{
    (void)cg;
    struct gen_lazy g = {set, nset};
    if (n != NULL) {
        (void)velo_ast_walk(n, mod, gen_collect_lazy_step, &g);
    }
}

static int
gen_collect_lazy(const cg_t *cg, const velo_ast_node_t **set)
{
    int n = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL) {
            gen_collect_lazy_walk(cg, d->mod_id, d->b, set, &n);
        } else if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (md->b != NULL) {
                    gen_collect_lazy_walk(cg, md->mod_id, md->b, set, &n);
                }
            }
        }
    }
    return n;
}

/* The STRUCT_DECL whose methods container holds @p fn, or NULL for a plain
 * declaration. Generic over anything a struct body can hold — generators and
 * async methods both take their owner-qualified names through it (was
 * gen_owner_struct; renamed when async methods became its second consumer). */
const velo_ast_node_t *
cg_method_owner_struct(const cg_t *cg, const velo_ast_node_t *fn)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || d->b == NULL) {
            continue;
        }
        for (size_t m = 0; m < d->b->items.count; m++) {
            if (d->b->items.items[m] == fn) {
                return d;
            }
        }
    }
    return NULL;
}

/* `velo_gen_<mangled>` — the step family's name stem for @p gen. A METHOD
 * generator is owner-qualified (`velo_gen_<Struct>___S___<name>`), mirroring
 * the `velo_user_<Struct>___S___<method>` call naming — two structs may each
 * declare a generator `multiples`. Exported: lower_native_for (codegen.c)
 * spells the same names at the pull site. */
cx_node_t *
cg_gen_name(cg_t *cg, const velo_ast_node_t *gen)
{
    const velo_ast_node_t *owner = cg_method_owner_struct(cg, gen);
    if (owner == NULL) {
        return cx_delegate2(cg, cx_emit_user_name_pfx, gen->mod_id, gen,
                            "velo_gen_", NULL, 0, NULL);
    }
    return cx_member_cname(cg, "velo_gen_", owner->mod_id, owner, gen->text,
                           gen->text_len);
}

/* In-TU shorthand for cg_gen_name (13 call sites; kept for brevity). */
static cx_node_t *
gen_name(cg_t *cg, const velo_ast_node_t *gen)
{
    return cg_gen_name(cg, gen);
}

/* Fill a lazy generator instance's PARAMETER MEMBERS at a pull site: the
 * method form's receiver into parameter 0, then every bound argument — a
 * written positional, a keyword argument's value, or an omitted parameter's
 * default — into its own parameter's member. @p lv is the instance's C
 * lvalue prefix, already carrying its trailing `.` or `->`
 * (`velo__gsi3.`, `velo__g->velo__d0->`); it is copied, not borrowed, so a
 * caller's stack buffer is fine.
 *
 * ONE emitter for BOTH pull sites — lower_native_for's inline instance
 * (codegen.c) and the delegation site's arena-allocated one below — because
 * they must bind identically to each other, to the gate (gen_lazy_args_ok)
 * and to the VM (compile_bound_args). The two inline copies this replaced
 * indexed the WRITTEN argument list in parallel with the parameter list,
 * which left an omitted default's member at its `{0}` value: a silent wrong
 * answer, never a compile error.
 *
 * a METHOD form over a STRUCT receiver then checks the
 * filled `self` and, when it is None (a NULL pointer), latches the eager
 * call's fault (cx_method_on_none_latch: VELO_LANG_FAULT_METHOD_ON_NONE_FMT,
 * one copy) and runs @p bail -- AFTER every argument, BEFORE the instance
 * mints, the VM's GEN_MAKE order. Before this the pull ran a body that never
 * reads `self` (p08 printed `t 3`). The program threads velo__err: a struct
 * method call is fallible (node_has_fallible). An enum's self is a value. */
cx_node_t *
cg_gen_fill_params(cg_t *cg, uint16_t mod, const velo_ast_node_t *call,
                   const velo_ast_node_t *gen, const char *lv, const char *bail)
{
    cx_node_t *seq = cx_seq(cg);
    /* THE UNWRAPPED CALL, NEVER THE `!`. A fallible pull site writes
     * `for x in gen(...)!`, so the for's iterable is a TRYPROP and the
     * classifier hands the CALL under it back through its out-parameter
     * (native_gen_lazy_callee). Two sites deriving that separately is the
     * defect class slice 2a paid for twice; the out-parameter collapses the
     * copies and THIS ASSERT is the other half of that rule — where two
     * sites must agree and disagreement is not a diagnostic, say so.
     *
     * ASSERT FIRST, ON A SAVED PREDICATE, then cg_fail: written the other way
     * round the assert is dead, because cg_fail sets cg->failed. Both halves
     * are load-bearing, and the cg_fail is NOT redundant with the bind check
     * below: a TRYPROP carries no arguments, so binding it to a generator
     * whose every parameter is DEFAULTED SUCCEEDS and quietly fills the
     * defaults in place of what the caller wrote — a wrong answer, not a
     * refusal. This arm keys on the node KIND, so it refuses under NDEBUG
     * too. */
    bool call_is_wrapped = call != NULL && call->kind == VELO_AST_TRYPROP;
    assert(!call_is_wrapped);
    if (call_is_wrapped) {
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a lazy generator pull site reached the emitter still wrapped "
                "in its `!` (classifier/emitter drift)");
        return seq;
    }
    const velo_ast_node_t *recv = cg_gen_lazy_recv(call);
    size_t self_off = recv != NULL ? 1u : 0u;
    if (recv != NULL) {
        const velo_ast_node_t *sprm = gen->items.items[0];
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "%s", lv));
        cx_push(cg, seq, cx_ident(cg, sprm->text, sprm->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq,
                lower_native_expr_to(cg, mod, recv, param_ctype(cg, sprm)));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    velo_bind_result_t res;
    if (!cg_gen_lazy_bind(call, gen, &res)) {
        /* The classifier proved this bind succeeds — reaching here is gate
         * drift, the file's own belt convention. */
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "a lazy generator pull reached the emitter with arguments "
                "that do not bind to its parameters");
        return seq;
    }
    /* One statement per argument, in evaluation order when it shows
     * (velo_ast_bind_eval_order), else in parameter order, as
     * compile_bound_args evaluates them. */
    int order[VELO_AST_BIND_UNITS];
    bool reorder = false;
    int norder = velo_ast_bind_eval_order(&res, order, &reorder);
    for (int k = 0; k < (reorder ? norder : res.nfixed); k++) {
        int i = reorder ? order[k] : k;
        if (i >= res.nfixed || res.fixed[i] == NULL) {
            continue; /* a member per fixed parameter; an OUT slot (a
                         generator has a body: belt) has none */
        }
        const velo_ast_node_t *prm = gen->items.items[self_off + (size_t)i];
        /* A DEFAULT belongs to the CALLEE's module — lowered there, matching
         * the gate and the VM's cur_mod switch. ONE copy of the rule, shared
         * with the eager call path (bound_arg_mod's doc names every reader). */
        uint16_t amod = bound_arg_mod(prm, res.fixed[i], gen, mod);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "%s", lv));
        cx_push(cg, seq, cx_ident(cg, prm->text, prm->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(
            cg, seq,
            lower_native_expr_to(cg, amod, res.fixed[i], param_ctype(cg, prm)));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    if (recv != NULL && ctype_of(recv) == CT_STRUCT) {
        const velo_ast_node_t *sprm = gen->items.items[0];
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "if (%s", lv));
        cx_push(cg, seq, cx_ident(cg, sprm->text, sprm->text_len));
        cx_push(cg, seq, cx_text(cg, " == NULL) { "));
        cx_push(cg, seq, cx_method_on_none_latch(cg, gen->text, gen->text_len));
        cx_push(cg, seq, cx_textf(cg, "%s }\n", bail));
    }
    return seq;
}

/* The yielded element's ctype/decl/type triple, off the generator's
 * List[T] type — through cg_gen_list_type, which looks through a fallible
 * generator's `!` (see its contract: the raw return type's element is the
 * whole LIST there, and using it emitted `*velo__out = i;` against a
 * `velo_list_i64 **`). */
static cg_ctype_t
gen_elem_of(const cg_t *cg, const velo_ast_node_t *gen,
            const velo_ast_node_t **sd, const struct velo_lang_type **lt)
{
    const struct velo_lang_type *ret = cg_gen_list_type(gen);
    /* The step's out slot spells the element's C type, so a handle's decl
     * counts here (container_elem_decl_of). */
    *sd = container_elem_decl_of(ret);
    *lt = container_elem_type_of(ret);
    return container_elem_ctype_of(ret);
}

/* The step signature's threaded tail after the state pointer: arena, then
 * files/err exactly as every native helper threads them. */
static cx_node_t *
gen_step_threads(cg_t *cg, bool defn)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, defn ? "velo_arena_t *velo__arena" : "velo_arena_t *"));
    if (cg->native_has_files) {
        cx_push(cg, seq,
                cx_text(cg, defn ? ", velo_lang_file_pool_t *velo__files"
                                 : ", velo_lang_file_pool_t *"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq,
                cx_text(cg, defn ? ", velo_chan_pool_t *velo__chans"
                                 : ", velo_chan_pool_t *"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq,
                cx_text(cg, defn ? ", velo_lang_socket_pool_t *velo__sockets"
                                 : ", velo_lang_socket_pool_t *"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq,
                cx_text(cg, defn ? ", velo_error_code_t *velo__err"
                                 : ", velo_error_code_t *"));
    }
    return seq;
}

/* @ref cg_gen_close_call (codegen_async_internal.h): the step call's threaded
 * arguments, spelled as lower_native_for and the delegation arm spell them. */
cx_node_t *
cg_gen_close_call(cg_t *cg, const velo_ast_node_t *gen, const char *inst,
                  const char *why)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cg_gen_name(cg, gen));
    cx_push(
        cg, seq,
        cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "close(%s, velo__arena", inst));
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, ", velo__files"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, ", velo__chans"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq, cx_text(cg, ", velo__sockets"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, ", velo__err"));
    }
    if (cg->trace_gen) {
        cx_push(cg, seq, cx_textf(cg, ", %s", why));
    }
    cx_push(cg, seq, cx_text(cg, ");"));
    return seq;
}

/* What each state of a generator's step persists:
 * gen_point_keeps tabulated over the step's locals -- row k (1..N) resume
 * point k's set, row 0 the params (the entry state). Built by
 * gen_keep_table, read only through gen_kept. */
typedef struct {
    bool *v;      /* nrows * ncols, row-major */
    size_t nrows; /* the plan's points + 1 */
    size_t ncols; /* the step's locals (local_set_t.count) */
    /* Per column, the FRAME MEMBERS of that local: one per
     * identity it is bound at (cg_frame_collect_idents), ordinal 1 the bare
     * name. A kept column keeps EVERY member -- the plan's live sets are by
     * NAME (the VM's slot model, gen_plan.h), and a member the name does not
     * currently hold is dead by the checker's flow typing (a read sees the
     * identity of the binding that reaches it), so over-keeping it costs a
     * copy and never a wrong read -- and that STALE member
     * is poisoned right after the restore (`mv`); a dead column's members
     * are ALL poisoned. */
    struct cg_frame_idents *ids;
    /* Per (row, col, member), whether a KEPT column's member is live there:
     * the member liveness of a filtered gen plan per member
     * (gen_member_live), so the poison also covers a STALE member of a
     * still-live name -- the identity the name does not hold at that
     * point. nrows * ncols * CG_FRAME_MAX_IDENTS; filled only for a
     * column with more than one member (gen_member_kept answers true for
     * the rest), NULL when no column has one. */
    bool *mv;
} gen_keep_t;

/* How many FRAME MEMBERS local @p col has (0 for a table whose ids were never
 * built -- a cg_fail before gen_keep_table filled it). */
static int
gen_nmembers(const gen_keep_t *t, size_t col)
{
    return t->ids != NULL && col < t->ncols ? t->ids[col].count : 0;
}

/* The spelling of member @p k (1-based) of local @p col of @p all: an
 * arena-copied CX_IDENT for the bare ordinal 1 (no borrow of the
 * local_set_t), `<name>___R___<k>` after (cg_frame_member_spelling). */
static cx_node_t *
gen_member(cg_t *cg, const local_set_t *all, size_t col, int k)
{
    uint32_t nlen = (uint32_t)strlen(all->names[col]);
    return k <= 1 ? cx_copy_n(cg, CX_IDENT, all->names[col], nlen)
                  : cg_frame_member_spelling(cg, all->names[col], nlen, k);
}

/* Does state @p row keep local @p col? False outside the table. */
static bool
gen_kept(const gen_keep_t *t, size_t row, size_t col)
{
    return row < t->nrows && col < t->ncols && t->v[row * t->ncols + col];
}

/* The index of (row @p row, column @p col, member @p k (1-based)) in
 * gen_keep_t.mv. */
static size_t
gen_member_slot(const gen_keep_t *t, size_t row, size_t col, int k)
{
    return (row * t->ncols + col) * CG_FRAME_MAX_IDENTS + (size_t)(k - 1);
}

/* Is member @p k of KEPT local @p col live at state @p row?
 * True for a one-member column and for a table with no member rows: the
 * column's own gen_kept verdict is the whole answer there. */
static bool
gen_member_kept(const gen_keep_t *t, size_t row, size_t col, int k)
{
    if (t->mv == NULL || col >= t->ncols || row >= t->nrows ||
        t->ids[col].count <= 1) {
        return true;
    }
    return t->mv[gen_member_slot(t, row, col, k)];
}

/* Everything the generator step walker threads UNCHANGED from
 * emit_native_gen_machinery down to every arm: which generator is being
 * lowered, its module, its locals, the two site tables the state struct's
 * per-site fields are indexed by, and the gen plan with what each of its
 * resume points persists.
 *
 * Bundled rather than passed one by one because the walk has FIVE recursive
 * call sites carrying SIX arms (if, match, the while and delegation loops,
 * and the range/indexed fors sharing one site) and the alternative is a
 * twelve-argument call repeated at each — the shape in which a transposed
 * pair of `int` arguments still compiles. Only `state`,
 * `seq_ctr` and the enclosing-loop context vary down the walk, so those stay
 * explicit. */
typedef struct {
    const velo_ast_node_t *gen; /* the generator whose step fn is emitting */
    uint16_t mod;               /* gen->mod_id; constant for the whole walk */
    const local_set_t *all;     /* every param/local: a C local of the step */
    const velo_ast_node_t **dsites; /* yield-bearing delegation for sites */
    int ndsites;
    const velo_ast_node_t **rsites; /* yield-bearing plain-for sites */
    int nrsites;
    /* The gen plan (gen_plan.h): the RESUME POINTS a yield
     * is numbered by. */
    const velo_lang_gen_plan_t *plan;
    /* What each state persists (gen_keep_t). */
    const gen_keep_t *keep;
} gen_walk_t;

/* True when a yield-bearing plain-`for` site iterates an INDEXED collection (a
 * list, a string, or a set) rather than a range — the coop-for split, reached
 * here through the one admitted-ctype test so the gate
 * (for_indexed_resumable_ok) and this emitter cannot disagree about the
 * ITERABLE's TYPE. They deliberately DO differ on the for's SHAPE: since
 * COOP-DICT the gate also refuses a multi-target `for k, v in d`
 * (items.count > 0), which this test does not look at. Safe by ORDER — the
 * gate refuses first, so this emitter is never reached for one — but the
 * guarantee above is about the ctype, not about every property.
 *
 * A NAMED PREDICATE because it decides two things that must match or the step
 * fn writes through a field that was never declared: WHICH per-site field the
 * state struct carries (`velo__gidx<n>` for an indexed site, `velo__gstop<n>`
 * for a range one — two roles, so two names rather than one field read two
 * ways), and WHICH arm emit_gen_branch takes. */
static bool
gen_rsite_is_indexed(const velo_ast_node_t *site)
{
    return coop_for_iter_ctype_ok(ctype_of(site->b));
}

/* THE PERSISTED SET of resume point @p pt (DEC-568-5 (a)):
 * true when the step keeps C local @p name across that suspension -- a
 * LOCAL entry of the gen plan's live set at @p pt, or the loop variable of
 * a RANGE `for` the point sits in (the plan's CURSOR of that loop: the head
 * test and the advance read the variable, a C local no LOCAL entry carries
 * -- gen_plan.h's live-set rule (c)). An INDEXED `for`'s cursor is the
 * struct's own `velo__gidx<n>` field and its variable the element, kept
 * only when the plan says it is read; a delegation's handle is the struct's
 * `velo__d<n>`; neither is a C local.
 *
 * THE ONE TEST. gen_keep_table tabulates it once per generator and every
 * reader reads that table: the YIELD arm's persist (gen_persist_locals,
 * with the S1 recorder's PERSIST note), the resume dispatch's restore
 * (emit_gen_machinery_planned) and poison (gen_poison_dead), and the state
 * struct's member list (gen_keep_member). A local outside a point's set is
 * neither persisted nor restored there but POISONED (DEC-568-5 (a)): an
 * under-approximation in the plan reads a trap value, never a plausible
 * stale or zero one. */
static bool
gen_point_keeps(const velo_lang_gen_plan_t *plan,
                const velo_lang_gen_point_t *pt, const char *name, uint32_t len)
{
    for (uint32_t k = 0; k < pt->nlive; k++) {
        const velo_lang_gen_live_t *lv = &plan->live[pt->live_first + k];
        const char *t = NULL;
        uint32_t tl = 0;
        if (lv->kind == VELO_LANG_GEN_LIVE_LOCAL) {
            t = lv->name;
            tl = lv->name_len;
        } else if (lv->kind == VELO_LANG_GEN_LIVE_CURSOR && lv->node != NULL &&
                   lv->node->kind == VELO_AST_FOR &&
                   !gen_rsite_is_indexed(lv->node)) {
            t = lv->node->text;
            tl = lv->node->text_len;
        }
        if (t != NULL && tl == len && memcmp(t, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* The read filter of member @p k's plan: every read counts but
 * a read of the name at ANOTHER of its members -- resolved exactly as the
 * step's own read sites resolve it (cg_alloc_use_ident: the IDENT's stamped
 * identity among the collected ones). An unstamped read, or one no member
 * represents, counts for every member (conservative: kept, never
 * poisoned). */
struct gen_member_filter {
    const char *name;
    uint32_t len;
    const struct cg_frame_idents *ids;
    int k;
};

static bool
gen_member_read_counts(void *ctx, const velo_ast_node_t *ident)
{
    const struct gen_member_filter *f = ctx;
    if (ident->text_len != f->len ||
        memcmp(ident->text, f->name, f->len) != 0 || ident->rtype == NULL) {
        return true;
    }
    struct velo_lang_type scratch;
    struct local_ident want = cg_ident_identity(ident, &scratch);
    int ord = cg_frame_ordinal(f->ids, &want);
    return ord == 0 || ord == f->k;
}

/* Is member @p k of local @p name live at point @p pt of @p fplan, the
 * member's filtered plan? A LOCAL entry of the name (a read at THIS member
 * is reachable), or the CURSOR of a range `for` whose variable is the name
 * and whose own binding is this member -- gen_point_keeps' two rules, per
 * member. */
static bool
gen_member_live(const cg_t *cg, const velo_lang_gen_plan_t *fplan,
                const velo_lang_gen_point_t *pt, const char *name, uint32_t len,
                const struct cg_frame_idents *ids, int k)
{
    for (uint32_t i = 0; i < pt->nlive; i++) {
        const velo_lang_gen_live_t *lv = &fplan->live[pt->live_first + i];
        if (lv->kind == VELO_LANG_GEN_LIVE_LOCAL && lv->name_len == len &&
            memcmp(lv->name, name, len) == 0) {
            return true;
        }
        if (lv->kind == VELO_LANG_GEN_LIVE_CURSOR && lv->node != NULL &&
            lv->node->kind == VELO_AST_FOR && !gen_rsite_is_indexed(lv->node) &&
            lv->node->text_len == len &&
            memcmp(lv->node->text, name, len) == 0 &&
            cg_frame_bind_ordinal(cg, ids, lv->node, name, len) == k) {
            return true;
        }
    }
    return false;
}

/* Fill @p t->mv: for every column of @p all with more than one
 * member, one filtered gen plan per member (velo_lang_gen_plan_create_
 * filtered), whose points say where that member is live. Its points are
 * @p plan's own (the same walk), matched by ordinal. False with cg_fail on
 * a failure. */
static bool
gen_member_table(cg_t *cg, const velo_ast_node_t *gen,
                 const velo_lang_gen_plan_t *plan, const local_set_t *all,
                 gen_keep_t *t)
{
    for (size_t j = 0; j < t->ncols; j++) {
        if (t->ids[j].count <= 1) {
            continue;
        }
        if (t->mv == NULL) {
            t->mv = calloc(t->nrows * t->ncols * CG_FRAME_MAX_IDENTS,
                           sizeof *t->mv);
            if (t->mv == NULL) {
                cg_fail(cg, gen, VELO_ERROR_OUT_OF_MEMORY,
                        "out of memory building a generator's member sets");
                return false;
            }
        }
        uint32_t nlen = (uint32_t)strlen(all->names[j]);
        for (int k = 1; k <= t->ids[j].count; k++) {
            struct gen_member_filter f = {all->names[j], nlen, &t->ids[j], k};
            velo_lang_gen_plan_t *fplan = NULL;
            velo_error_code_t rc = velo_lang_gen_plan_create_filtered(
                cg->prog, gen, gen_member_read_counts, &f, &fplan);
            if (rc != VELO_SUCCESS || fplan->n_points != plan->n_points) {
                velo_lang_gen_plan_destroy(fplan);
                cg_fail(cg, gen, rc != VELO_SUCCESS ? rc : VELO_CG_UNSUPPORTED,
                        "internal: a generator member plan could not be "
                        "built");
                return false;
            }
            for (size_t p = 0; p < fplan->n_points; p++) {
                const velo_lang_gen_point_t *pt = &fplan->points[p];
                if (pt->ordinal == 0 || pt->ordinal >= t->nrows) {
                    continue; /* gen_keep_table already failed on it */
                }
                t->mv[gen_member_slot(t, pt->ordinal, j, k)] = gen_member_live(
                    cg, fplan, pt, all->names[j], nlen, &t->ids[j], k);
            }
            velo_lang_gen_plan_destroy(fplan);
        }
    }
    return true;
}

/* Fill @p t with gen_point_keeps over @p all for every point of @p plan:
 * row 0 the params of @p gen (the entry state), row k (1..N) point k's set.
 * False with cg_fail on an allocation failure or a point numbered outside
 * 1..N; release with free(t->v), free(t->ids) and free(t->mv) either
 * way. */
static bool
gen_keep_table(cg_t *cg, const velo_ast_node_t *gen,
               const velo_lang_gen_plan_t *plan, const local_set_t *all,
               gen_keep_t *t)
{
    t->nrows = plan->n_points + 1;
    t->ncols = all->count;
    t->v =
        (bool *)calloc(t->nrows * (t->ncols > 0 ? t->ncols : 1), sizeof *t->v);
    t->ids = calloc(t->ncols > 0 ? t->ncols : 1, sizeof *t->ids);
    if (t->v == NULL || t->ids == NULL) {
        cg_fail(cg, gen, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory building a generator's persisted sets");
        return false;
    }
    for (size_t j = 0; j < t->ncols; j++) {
        uint32_t nlen = (uint32_t)strlen(all->names[j]);
        cg_frame_collect_idents(cg, gen->mod_id, gen, all->names[j], nlen,
                                &t->ids[j]);
        for (size_t i = 0; i < gen->items.count; i++) {
            const velo_ast_node_t *prm = gen->items.items[i];
            if (prm->text_len == nlen &&
                memcmp(prm->text, all->names[j], nlen) == 0) {
                t->v[j] = true;
            }
        }
        for (size_t k = 0; k < plan->n_points; k++) {
            const velo_lang_gen_point_t *pt = &plan->points[k];
            if (pt->ordinal == 0 || pt->ordinal >= t->nrows) {
                cg_fail(cg, pt->node, VELO_CG_UNSUPPORTED,
                        "internal: a generator plan point is numbered "
                        "outside 1..N");
                return false;
            }
            t->v[(size_t)pt->ordinal * t->ncols + j] =
                gen_point_keeps(plan, pt, all->names[j], nlen);
        }
    }
    return gen_member_table(cg, gen, plan, all, t);
}

/* True when local @p col is a member of the state struct: a param, or kept
 * by some resume point (any row of @p t). */
static bool
gen_keep_member(const gen_keep_t *t, size_t col)
{
    for (size_t k = 0; k < t->nrows; k++) {
        if (gen_kept(t, k, col)) {
            return true;
        }
    }
    return false;
}

/* Persist resume point @p ordinal's set (gen_point_keeps, row @p ordinal of
 * the walk's keep table) back into the state struct, before its yield. */
static cx_node_t *
gen_persist_locals(cg_t *cg, const gen_walk_t *gw, uint32_t ordinal)
{
    const local_set_t *all = gw->all;
    cx_node_t *seq = cx_seq(cg);
    for (size_t j = 0; j < all->count; j++) {
        if (!gen_kept(gw->keep, ordinal, j)) {
            continue;
        }
        uint32_t nlen = (uint32_t)strlen(all->names[j]);
        if (VELO_LANG_GEN_REC_ON()) {
            /* The S1 recorder: what this point persists must be the
             * plan's set (gen_plan_xcheck.c). */
            velo_lang_gen_rec_event_t ev = {
                .kind = VELO_LANG_GEN_REC_PERSIST,
                .backend = VELO_LANG_GEN_REC_NATIVE,
                .decl = gw->gen,
                .ordinal = ordinal,
                .pc = -1,
                .slot = -1,
                .name = all->names[j],
                .name_len = nlen,
            };
            velo_lang_gen_rec_note(&ev);
        }
        for (int k = 1; k <= gen_nmembers(gw->keep, j); k++) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo__g->"));
            cx_push(cg, seq, gen_member(cg, all, j, k));
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq, gen_member(cg, all, j, k));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    }
    return seq;
}

static void emit_gen_branch(cg_t *cg, cx_node_t *fn, const gen_walk_t *gw,
                            const velo_ast_node_t *block, int *state,
                            int *seq_ctr, const loop_ctx_t *lctx);

/* THE STEP's FAULT LEAVE at an edge of its own (a yield, a delegation's
 * end, a construct's head): with a fault latched, site @p site (when > 0,
 * first wins) is recorded, the defers and errdefers armed here run
 * (lower_fault_defers, the sync body's chain), and the step returns DONE,
 * the latch carrying the fault to its consumer. Every such edge leaves
 * through this, so no step returns over what it armed.
 *
 * A HEAD (an if/elif or while condition, a for's range bound, a match
 * scrutinee) is evaluated inline into the C branch, so it has no statement
 * of its own to blame: its leave sits right after the head is evaluated
 * (a poisoned head may still pick a branch whose first yield would leave
 * first) and again at the construct's JOIN label, which every exit path
 * reaches. A fault already positioned inside the construct wins the site
 * (first wins); the head's leave supplies it only when the head faulted. */
static void
emit_gen_fault_leave(cg_t *cg, cx_node_t *fn, int site)
{
    if (!cg->native_has_fallible) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    cg->indent++;
    if (site > 0) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo_cgsite(%d);\n", site));
    }
    cx_push(cg, fn, lower_fault_defers(cg, cg->frame_mod));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, lower_native_error_bail(cg, cg->frame_mod));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* A yield-bearing if/elif/else as a manual goto machine (the emit_async_if
 * shape without task parks). @p lctx passes THROUGH unchanged: a break in an
 * `if` branch belongs to the loop enclosing the `if`. */
static void
emit_gen_if(cg_t *cg, cx_node_t *fn, const gen_walk_t *gw,
            const velo_ast_node_t *n, int *state, int *seq_ctr,
            const loop_ctx_t *lctx)
{
    /* An `elif` is a nested IF in the else slot, recursed into DIRECTLY
     * (below) rather than through emit_gen_branch's own per-statement loop —
     * so unlike every statement that loop dispatches, nothing has yet
     * pointed cur_fault_site at THIS node. Re-deriving it here is a no-op
     * for the top-level call (the loop already set it to this same node)
     * and the fix for a recursed `elif` (which would otherwise keep
     * reporting the OUTERMOST `if`'s site for a fault in its own,
     * different-line condition). */
    int saved_site = cg->cur_fault_site;
    const velo_ast_node_t *saved_site_node = cg->cur_fault_node;
    if (cg->native_has_fallible) {
        cg->cur_fault_site = cg_fault_site_index(cg, gw->mod, n);
        cg->cur_fault_node = n;
    } else if (cg->native_depth_fatal) {
        cg->cur_fault_node = n; /* the fatal recursion guard's */
        cg->cur_fault_mod = gw->mod;
    }
    int k = ++(*seq_ctr);
    bool has_else = n->c != NULL;
    {
        /* The generator step fn is a second goto machine with the same
         * obligation — and it had NONE of it. The EAGER lowering of the same
         * body emits the latch term; the lazy one did not. */
        char gif_end[24];
        snprintf(gif_end, sizeof gif_end, "gif%d_end", k);
        emit_latch_skip_to(cg, fn, /*task=*/NULL, gif_end);
    }
    /* THE HEAD IS CHECKED BEFORE THE BRANCH, not after it (a poisoned condition
     * can evaluate either way, and when it evaluates to whatever makes the THEN
     * branch run, that branch's own first statement — if it is a yield —
     * returns out through its OWN already-latched entry guard before ever
     * reaching this construct's join label, so a check placed only at the join
     * never fires. Decomposing into a temp here means the check runs exactly
     * once, unconditionally, before either branch is taken — it cannot be
     * skipped by what the condition happens to evaluate to. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "bool velo__gifc%d = !(", k));
    cx_push(cg, fn, lower_native_expr(cg, gw->mod, n->a));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "if (velo__gifc%d) goto velo__gif%d_%s;\n", k, k,
                     has_else ? "else" : "end"));
    emit_gen_branch(cg, fn, gw, n->b, state, seq_ctr, lctx);
    if (has_else) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "goto velo__gif%d_end;\n", k));
        cx_push(cg, fn, cx_textf(cg, "velo__gif%d_else:;\n", k));
        if (n->c->kind == VELO_AST_IF) {
            emit_gen_if(cg, fn, gw, n->c, state, seq_ctr, lctx);
        } else {
            emit_gen_branch(cg, fn, gw, n->c, state, seq_ctr, lctx);
        }
    }
    cx_push(cg, fn, cx_textf(cg, "velo__gif%d_end:;\n", k));
    emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
    cg->cur_fault_site = saved_site;
    cg->cur_fault_node = saved_site_node;
}

/* A yield-bearing `match` as a manual goto machine in the step fn — the
 * emit_async_match shape with the yield walker in place of the park one. The
 * subject eval and every arm test are the SHARED emit_goto_match_{subject,
 * arm_test}, so the two machines admit and lower one pattern set.
 *
 * On resume the dispatch lands INSIDE an arm's body, past the subject eval and
 * every arm test — harmless for the same reason as in a task: the subject temp
 * is read only pre-yield, and every capture is a persisted state-struct field
 * restored at step entry (collect_locals' MATCH arm collects them).
 *
 * Arm bodies walk WITH the enclosing loop context @p lctx, as
 * emit_async_match's have: a break/continue in an arm is
 * the step walker's own BREAK / CONTINUE arm, its target the exit plan's.
 * Until S6 the arms walked context-free and the generator loop gate declined
 * any loop with a break/continue in an arm. */
static void
emit_gen_match(cg_t *cg, cx_node_t *fn, const gen_walk_t *gw,
               const velo_ast_node_t *st, int *state, int *seq_ctr,
               const loop_ctx_t *lctx)
{
    unsigned mid = cg->match_seq++;
    /* A generator step fn reserves no resume states, so it can host no park:
     * NULL task/state (native_gen_match_ok refuses a parking subject, so a
     * park arriving here is gate/emitter drift and fails loudly). */
    cg_ctype_t sct = emit_goto_match_subject(cg, fn, gw->mod, /*task=*/NULL, st,
                                             mid, /*all=*/NULL,
                                             /*state=*/NULL);
    /* THE SCRUTINEE IS CHECKED RIGHT AFTER IT IS EVALUATED, before any arm
     * is even tested: a WILDCARD arm's
     * test is the literal `1` — it matches regardless of what the
     * (possibly poisoned) scrutinee evaluated to — so a check placed only
     * at this match's own join label never fires when the wildcard arm's
     * first statement is a yield: that yield returns out through its own
     * already-latched entry guard first. Checking here, before any arm
     * test runs, cannot be skipped by which arm ends up "matching". */
    emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
    for (size_t i = 0; i < st->items.count; i++) {
        const velo_ast_node_t *arm = st->items.items[i];
        emit_goto_match_arm_test(cg, fn, gw->mod, /*task=*/NULL, st->a, arm->a,
                                 arm->b, sct, mid, i + 1);
        emit_gen_branch(cg, fn, gw, arm->c, state, seq_ctr, lctx);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "goto velo__match%u_end;\n", mid));
        cx_push(cg, fn, cx_textf(cg, "velo__match%u_a%zu:;\n", mid, i + 1));
    }
    emit_match_dead_edge(cg, fn, st);
    cx_push(cg, fn, cx_textf(cg, "velo__match%u_end:;\n", mid));
    emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
}

/* The gen plan's S1 recorder (gen_plan.h; Debug builds, a test's sink
 * only): resume state @p n of generator @p gen is YIELD @p node, inside the
 * step loops @p lctx chains (noted outermost first). */
static void
gen_rec_point(const velo_ast_node_t *gen, const velo_ast_node_t *node, int n,
              const loop_ctx_t *lctx)
{
    uint32_t depth = 0;
    for (const loop_ctx_t *l = lctx; l != NULL; l = l->parent) {
        depth++;
    }
    const velo_ast_node_t **loops =
        depth > 0 ? (const velo_ast_node_t **)malloc(depth * sizeof *loops)
                  : NULL;
    if (depth > 0 && loops == NULL) {
        return; /* a test instrument: a missed note fails its cross-check */
    }
    uint32_t at = depth;
    for (const loop_ctx_t *l = lctx; l != NULL; l = l->parent) {
        loops[--at] = l->node;
    }
    velo_lang_gen_rec_event_t ev = {
        .kind = VELO_LANG_GEN_REC_POINT,
        .backend = VELO_LANG_GEN_REC_NATIVE,
        .decl = gen,
        .node = node,
        .ordinal = (uint32_t)n,
        .pc = -1,
        .loops = loops,
        .nloops = depth,
        .slot = -1,
    };
    velo_lang_gen_rec_note(&ev);
    free((void *)loops);
}

/* The gen plan's S1 recorder: what yield-bearing plain-for @p st's loop
 * re-reads every pass -- an @p indexed iterable at its head (a bare name; a
 * hoisted iterable notes nothing). A range re-reads nothing: its bounds and
 * a non-literal step are read once, into the step frame (`velo__gstop<n>`,
 * `velo__gstep<n>`). */
static void
gen_rec_reread(const velo_ast_node_t *gen, const velo_ast_node_t *st,
               bool indexed)
{
    const velo_ast_node_t *rr = indexed ? st->b : NULL;
    if (rr == NULL || rr->kind != VELO_AST_IDENT) {
        return;
    }
    velo_lang_gen_rec_event_t ev = {
        .kind = VELO_LANG_GEN_REC_REREAD,
        .backend = VELO_LANG_GEN_REC_NATIVE,
        .decl = gen,
        .node = st,
        .pc = -1,
        .slot = -1,
        .name = rr->text,
        .name_len = rr->text_len,
    };
    velo_lang_gen_rec_note(&ev);
}

/* One read of an indexed yield-bearing `for`'s iterable: the frame field a
 * non-name iterable was evaluated into (for_iter_hoists; set once by the
 * site's setup, so a resume re-reads the same list), else the bare name. */
static cx_node_t *
gen_iter_read(cg_t *cg, uint16_t mod, const velo_ast_node_t *st, int ri)
{
    if (!for_iter_hoists(st)) {
        return lower_native_expr(cg, mod, st->b);
    }
    return cx_textf(cg, "velo__g->velo__gitr%d", ri);
}

/* A yield-bearing range `for`'s STEP operand: its once-evaluated field
 * (velo__gstep<ri>) when only the run knows it (@p runtime), else the literal
 * step, or 1 when absent. */
static cx_node_t *
gen_range_step(cg_t *cg, uint16_t mod, const velo_ast_node_t *rstep,
               bool runtime, int ri)
{
    if (runtime) {
        return cx_textf(cg, "velo__g->velo__gstep%d", ri);
    }
    return rstep != NULL ? lower_native_expr(cg, mod, rstep) : cx_text(cg, "1");
}

/* The universal step-body walker — the gate's construct set, arm for arm. */
static void
emit_gen_branch(cg_t *cg, cx_node_t *fn, const gen_walk_t *gw,
                const velo_ast_node_t *block, int *state, int *seq_ctr,
                const loop_ctx_t *lctx)
{
    uint16_t mod = gw->mod;
    const velo_ast_node_t *gen = gw->gen;
    const velo_ast_node_t *esd = NULL;
    const struct velo_lang_type *elt = NULL;
    cg_ctype_t ect = gen_elem_of(cg, gen, &esd, &elt);
    /* The gen walker is a DEFER SCOPE like emit_async_branch (the same
     * walker-not-call-site seam): the block's own defers emit at its
     * fall-through and pop; a yield is a SUSPENSION, not an exit, so
     * nothing emits there; the exhaustion edges (the bare return / the
     * step fn's fall-off tail) emit ALL armed. */
    int velo_dmark = cg->n_eu_defers;
    /* Saved/restored exactly like emit_async_branch's own cursor: this walker
     * recurses into nested blocks (if/while/match arms), and each level's
     * statements are their own fault sites — an inner block must not leave the
     * cursor on its own last statement once control returns to the enclosing
     * one. */
    int velo_saved_site = cg->cur_fault_site;
    const velo_ast_node_t *velo_saved_site_node = cg->cur_fault_node;
    const velo_ast_node_t *velo_saved_rec = cg->exit_rec_key;
    /* The S0 recorder's view of the open step loops. */
    const loop_ctx_t *velo_saved_lctx = cg->rec_lctx;
    if (lctx != NULL) {
        /* The generator body's top level passes no loop context: the
         * recorder's view stays as it was. */
        cg->rec_lctx = lctx;
    }
    for (size_t i = 0; i < block->items.count && !cg->failed; i++) {
        const velo_ast_node_t *st = block->items.items[i];
        /* A statement boundary: declare what the last one reserved. */
        cg_fn_seq_drain(cg);
        /* The exit plan's S0 recorder key (exit_plan.h): per statement. */
        cg->exit_rec_key = velo_saved_rec;
        (void)cg_exit_rec_stmt(cg, st);
        /* THIS STATEMENT IS THE FAULT SITE (T2b) — the same
         * per-statement cursor emit_async_branch's loop sets beside its own
         * classify call, so a yield/delegation bail below can report it via
         * `velo_cgsite(cg->cur_fault_site)` exactly as lower_native_stmt's own
         * jump edge does for every statement that falls through to the
         * generic case at the foot of this loop. Without this, a generator's
         * OWN fault (a `yield xs[99]` whose index is out of range, or a
         * `yield from` that delegates into a faulting/too-deep generator)
         * carried no site at all, and whichever statement's bail happened to
         * call velo_cgsite() FIRST elsewhere — typically the consuming `for`
         * or eager binding, once the fault had propagated all the way back
         * out — won the first-wins latch instead. */
        if (cg->native_has_fallible) {
            cg->cur_fault_site = cg_fault_site_index(cg, mod, st);
            cg->cur_fault_node = st;
        } else if (cg->native_depth_fatal) {
            cg->cur_fault_node = st; /* the fatal recursion guard's */
            cg->cur_fault_mod = mod;
        }
        if (st->kind == VELO_AST_YIELD) {
            /* ALREADY LATCHED? End the stream before persisting, before
             * numbering a resume state, and before evaluating the yielded
             * expression — which reads locals like any other and crashed on one
             * the latch had NULLed. The check further down catches a fault
             * raised BY that expression; it does nothing about a latch set
             * earlier in the same step. Hoisted rather than wrapped: wrapping
             * only the assignment would leave *velo__out stale and still
             * `return true`, handing the consumer a garbage element. */
            emit_gen_fault_leave(cg, fn, 0);
            /* Persist, park the resume state, hand the element out. THE
             * STATE NUMBER IS THE PLAN'S RESUME POINT: the
             * gen plan numbers every yield 1..N in its walk order, the
             * order the VM emits its GEN_YIELDs in; @p state counts the
             * points this walk lowered, checked against the plan after the
             * walk. */
            const velo_lang_gen_point_t *gpt =
                velo_lang_gen_plan_point(gw->plan, st);
            if (gpt == NULL) {
                cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                        "internal: the generator plan has no resume point "
                        "for this yield");
                return;
            }
            cx_push(cg, fn, gen_persist_locals(cg, gw, gpt->ordinal));
            int n = (int)gpt->ordinal;
            (*state)++;
            if (VELO_LANG_GEN_REC_ON()) {
                gen_rec_point(gw->gen, st, n, lctx);
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "velo__g->velo__state = %d;\n", n));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "*velo__out = "));
            cx_push(cg, fn, lower_native_expr_to(cg, mod, st->a, ect));
            cx_push(cg, fn, cx_text(cg, ";\n"));
            if (cg->native_has_fallible) {
                /* A fault in the yield expression latched velo__err and left
                 * *velo__out garbage — end the stream NOW rather than hand
                 * the consumer one bogus element (the VM aborts the pull at
                 * the fault; the entry guard alone was one element late).
                 *
                 * THIS IS THE JUMP EDGE for the yield's own expression —
                 * record its site before leaving, exactly
                 * as lower_native_stmt's jump edge does, so a fault here is
                 * blamed at the yield itself rather than at whatever
                 * statement observes it further out (first-wins protects a
                 * fault that latched EARLIER, inside the expression, from
                 * being reattributed here — this call only wins when nothing
                 * has claimed the site yet). */
                emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "return VELO_GEN_VALUE;\n"));
            cx_push(cg, fn, cx_textf(cg, "velo__gs%d:;\n", n));
            continue;
        }
        if (st->kind == VELO_AST_RETURN && st->a == NULL) {
            /* Exhaustion: the stream ends for good, so the edge runs every
             * armed defer (the with-file desugar's close rides this) — the
             * exit plan's RETURN obligations, as the VM's
             * generator chunk emits them; its GEN_FREEs (a delegation's inner
             * instance) are arena cells natively, noted by the recorder.
             * --trace-gen writes their `free`s first, the VM's order
             * (emit_return_gen_frees runs before the chain). */
            cx_push(cg, fn, cg_gen_frame_levels_end(cg, st));
            cx_push(cg, fn, lower_exit_defers(cg, mod, cg_plan_exit(cg, st)));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "return VELO_GEN_DONE;\n"));
            continue;
        }
        if (st->kind == VELO_AST_BREAK || st->kind == VELO_AST_CONTINUE) {
            /* The enclosing yield-bearing loop lowers as a goto machine, so its
             * break/continue is a goto to that loop's done / cont label. The
             * defers armed since the loop was ENTERED run first (the same
             * non-popping edge the sync break takes — this edge duplicates the
             * bodies rather than disarming them, because the loop may iterate
             * again through another path).
             *
             * lctx == NULL means the gate admitted a break the walker cannot
             * target — a break in a match arm, or one with no enclosing
             * goto-loop at all. Fail loudly; a bare C `break;` in the step fn
             * would not compile, and a goto to a stale label silently would. */
            if (lctx == NULL) {
                cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                        "break/continue with no enclosing generator loop "
                        "(gate/emitter drift)");
                return;
            }
            /* The plan's target is an open loop of this walker: the
             * innermost for an unnamed jump, any enclosing step loop for a
             * NAMED one (loop_ctx_resolve, the fourth reader
             * of the plan's target, S4). */
            const velo_lang_exit_t *gx = cg_plan_exit(cg, st);
            const loop_ctx_t *gtarget = loop_ctx_resolve(lctx, gx);
            if (gx != NULL && gtarget == NULL) {
                cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                        "internal: the exit plan's break/continue target is "
                        "not an open loop of this lowering");
                return;
            }
            if (gtarget != NULL && gtarget != lctx) {
                /* A NAMED jump to an enclosing step loop: the plan's
                 * defers, then each level it leaves (a delegation level's
                 * GEN_FREE note — its inner instance is an arena cell), then
                 * the goto. A step loop carries no rewind. */
                cx_push(cg, fn, lower_exit_defers(cg, mod, gx));
                cx_push(cg, fn,
                        lower_async_edge_rewinds(cg, gx, lctx, gtarget,
                                                 st->kind == VELO_AST_BREAK));
                cx_push(cg, fn,
                        lower_walker_goto(cg, /*task=*/NULL,
                                          st->kind == VELO_AST_BREAK
                                              ? gtarget->brk
                                              : gtarget->cont));
                continue;
            }
            /* The defers this edge owes (the ones armed since its loop was
             * entered), from the exit plan. A break of a
             * delegation loop ends its inner instance (an arena cell): the
             * S0 recorder notes the plan's GEN_FREE. */
            cx_push(cg, fn, lower_exit_defers(cg, mod, gx));
            if (st->kind == VELO_AST_BREAK && lctx->lazy) {
                if (lctx->gen_closes) {
                    VELO_LANG_EXIT_REC_NOTE(
                        VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                        VELO_LANG_EXIT_OB_GEN_CLOSE, lctx->node, 0);
                }
                VELO_LANG_EXIT_REC_NOTE(
                    VELO_LANG_EXIT_REC_NATIVE, cg->exit_rec_key,
                    VELO_LANG_EXIT_OB_GEN_FREE, lctx->node, 0);
                /* The inner instance's end, at the VM's GEN_FREE position
                 * (after the defers): closed when it owes one, its --trace-gen
                 * `free` written. */
                cx_push(
                    cg, fn,
                    cg_gen_walker_level_end(cg, lctx, cg_gen_trace_why(gx)));
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(
                cg, fn,
                cx_textf(cg, "goto velo__%s;\n",
                         st->kind == VELO_AST_BREAK ? lctx->brk : lctx->cont));
            continue;
        }
        /* SPELLED IDENTICALLY in native_gen_body_ok_r's IF arm — see there for
         * why the loop-control disjunct is not conditioned on lctx. */
        if (st->kind == VELO_AST_IF &&
            (gen_subtree_has_yield(st) || block_has_own_loop_ctrl(st))) {
            emit_gen_if(cg, fn, gw, st, state, seq_ctr, lctx);
            continue;
        }
        /* SPELLED IDENTICALLY in native_gen_body_ok_r's MATCH arm: a match
         * that yields, or one carrying a break/continue for an enclosing
         * step loop (the IF arm's rule, above). */
        if (st->kind == VELO_AST_MATCH &&
            (gen_subtree_has_yield(st) || block_has_own_loop_ctrl(st))) {
            emit_gen_match(cg, fn, gw, st, state, seq_ctr, lctx);
            continue;
        }
        if (st->kind == VELO_AST_WHILE && gen_subtree_has_yield(st)) {
            int k = ++(*seq_ctr);
            char brk[24];
            char cont[24];
            snprintf(brk, sizeof brk, "gw%d_done", k);
            snprintf(cont, sizeof cont, "gw%d_cont", k);
            /* domain_depth is INERT in a step fn and stays so by a CHECKER
             * rule, not by luck: "a generator body cannot open a Domain", so
             * no escape from a gen loop can ever cross one and the break arm
             * above never reads the field. .parent is likewise
             * read only by the S0 recorder today: native_gen_body_ok_r declines
             * any NAMED break/continue in a generator body outright, so
             * emit_gen_branch's BREAK/CONTINUE arm (below) never receives a
             * crossing one to resolve. Recorded the same way anyway, so the two
             * machines' contexts stay one shape. */
            loop_ctx_t body_ctx = {
                .parent = lctx,
                .brk = brk,
                .cont = cont,
                .domain_depth = cg->n_domain_marks,
                .node = st,
            };
            /* An unreferenced C label is a -Werror fault, so the `_cont` label
             * is emitted only when the body has a `continue`; a loop without
             * one stays byte-identical to what this emitter produced before
             * loop control was threaded. */
            bool need_cont =
                subtree_targets_this_continue(st->b, st->label, st->label_len);
            cx_push(cg, fn, cx_textf(cg, "velo__gw%d_top:;\n", k));
            emit_latch_skip_to(cg, fn, /*task=*/NULL, brk);
            /* THE HEAD IS CHECKED BEFORE THE BRANCH (see emit_gen_if's
             * identical comment) — a poisoned condition that evaluates to
             * "keep looping" would otherwise enter the body, whose own
             * first-statement yield returns out through its already-latched
             * entry guard before this loop's `done` label is ever reached. */
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "bool velo__gwc%d = !(", k));
            cx_push(cg, fn, lower_native_expr(cg, mod, st->a));
            cx_push(cg, fn, cx_text(cg, ");\n"));
            emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(
                cg, fn,
                cx_textf(cg, "if (velo__gwc%d) goto velo__gw%d_done;\n", k, k));
            emit_gen_branch(cg, fn, gw, st->b, state, seq_ctr, &body_ctx);
            if (need_cont) {
                cx_push(cg, fn, cx_textf(cg, "velo__gw%d_cont:;\n", k));
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "goto velo__gw%d_top;\n", k));
            cx_push(cg, fn, cx_textf(cg, "velo__gw%d_done:;\n", k));
            emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
            continue;
        }
        if (st->kind == VELO_AST_FOR && gen_subtree_has_yield(st)) {
            const velo_ast_node_t *icall = NULL;
            const velo_ast_node_t *inner =
                native_gen_lazy_callee(st->b, &icall);
            if (inner != NULL) {
                /* DELEGATION: an arena-allocated inner instance (recursive
                 * delegation makes the nesting unbounded, so it cannot be a
                 * by-value field), pulled by the inner's own step. */
                int di = gen_dsite_index(gw->dsites, gw->ndsites, st);
                if (di < 0) {
                    cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                            "generator delegation site not enumerated "
                            "(emitter drift)");
                    return;
                }
                int k = ++(*seq_ctr);
                if (VELO_LANG_GEN_REC_ON()) {
                    /* The gen plan's STORAGE row. */
                    velo_lang_gen_rec_event_t ev = {
                        .kind = VELO_LANG_GEN_REC_SITE,
                        .backend = VELO_LANG_GEN_REC_NATIVE,
                        .decl = gw->gen,
                        .node = st,
                        .pc = -1,
                        .storage = VELO_LANG_GEN_STORAGE_ARENA,
                        .slot = -1,
                    };
                    velo_lang_gen_rec_note(&ev);
                }
                /* A faulted step fn must leave BEFORE the inner generator's
                 * state is allocated and its CONSTRUCTOR ARGUMENTS evaluated —
                 * those read locals like any expression, and the latch may
                 * already have NULLed one. It also stops a latched step
                 * allocating and zeroing an inner state it will never use. */
                {
                    char gd_done[24];
                    snprintf(gd_done, sizeof gd_done, "gd%d_done", k);
                    emit_latch_skip_to(cg, fn, /*task=*/NULL, gd_done);
                }
                /* CHECKED. The NULL test below predates that
                 * slice and was never the problem — this site never crashed.
                 * What it did was WORSE: a failed allocation reported the
                 * generator as EXHAUSTED, so the enclosing `for` simply ended
                 * and the program printed a short answer and exited 0. The
                 * `velo_cgalloc` swap is the whole fix: the OOM is latched, so
                 * the caller's fault edge fires (and an infallible task takes
                 * velo_cgalloc's report-and-exit arm) instead of the run being
                 * silently truncated. VELO_GEN_DONE stays — with the latch set
                 * it is now "stop", not "finished". */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 "velo__g->velo__d%d = "
                                 "velo_cgalloc(velo__arena, sizeof "
                                 "*velo__g->velo__d%d);\n",
                                 di, di));
                emit_gen_fault_leave(cg, fn, 0);
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 "if (velo__g->velo__d%d == NULL) { return "
                                 "VELO_GEN_DONE; }\n",
                                 di));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_textf(cg, "*velo__g->velo__d%d = (", di));
                cx_push(cg, fn, gen_name(cg, inner));
                cx_push(cg, fn,
                        cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t){0};\n"));
                {
                    /* Receiver + every bound argument, through the ONE
                     * pull-site binder (kwargs and omitted defaults
                     * included), off the UNWRAPPED call — a fallible
                     * delegation is `yield from inner(n)!`. */
                    char lv[40];
                    snprintf(lv, sizeof lv, "velo__g->velo__d%d->", di);
                    /* A None receiver leaves through the delegation
                     * loop's done label, as the depth cap below does: it
                     * stamps the `yield from` statement's fault site (the
                     * VM blames the GEN_MAKE there) and stops the step. */
                    char nbail[40];
                    snprintf(nbail, sizeof nbail, " goto velo__gd%d_done;", k);
                    cx_push(
                        cg, fn,
                        cg_gen_fill_params(cg, mod, icall, inner, lv, nbail));
                }
                /* --trace-gen: the inner instance mints
                 * after its arguments, its parent this step's instance --
                 * the VM's GEN_MAKE in the outer's sub-VM. */
                char tinst[32];
                snprintf(tinst, sizeof tinst, "velo__g->velo__d%d", di);
                {
                    char trec[48];
                    snprintf(trec, sizeof trec, "&velo__g->velo__d%d->velo__tr",
                             di);
                    cx_push(cg, fn,
                            cg_gen_trace_mint(cg, inner, trec,
                                              VELO_GEN_TRACE_LAZY,
                                              "velo__g->velo__tr.inst"));
                }
                /* A FALLIBLE inner generator's failure PROPAGATES through
                 * this outer step: the inner writes its cgproto into a
                 * per-site local, the outer's own error-exit defers run, and
                 * the outer returns VELO_GEN_FAILED with that same cgproto —
                 * the tag is global, so the re-wrap is a plain copy. The
                 * outcome is compared EXPLICITLY (VELO_GEN_FAILED is truthy,
                 * so `if (!step(...))` would fall into the loop body on a
                 * failure). Only a fallible OUTER can host this: the checker
                 * refuses `yield from inner(...)!` in a non-fallible
                 * generator, so `velo__gerr` is always in scope here. */
                bool ifallible = cg_gen_is_fallible(inner);
                if (ifallible) {
                    cx_push(cg, fn, cx_indent(cg));
                    cx_push(cg, fn,
                            cx_textf(cg,
                                     "velo_cgproto velo__gde%d = {0, "
                                     "(void *)0};\n",
                                     k));
                }
                cx_push(cg, fn, cx_textf(cg, "velo__gd%d_top:;\n", k));
                /* THE DEPTH CAP, checked BEFORE the recursive
                 * call rather than after: making the call first would be
                 * the very C-stack recursion the cap exists to refuse.
                 * `velo_gen_depth_enter`/`_leave` (gen_depth.h) are the
                 * NATIVE mirror of the VM's gen_pull — one enter/leave pair
                 * per pull, so ONLY a genuine delegation chain (this call)
                 * ever nests them; the ordinary top-level consumption while
                 * in lower_native_for calls the same step function but
                 * never NESTS a second step call inside an in-flight one, so
                 * it needs no counter. A refusal here is a plain runtime
                 * fault — velo_cgfault, the same latch every other built-in
                 * fault (an out-of-range index, a null deref) uses — routed
                 * through the delegation loop's OWN done label exactly as a
                 * fault raised INSIDE the inner generator already is (its
                 * step returns DONE with the latch set; the next
                 * latch-guarded statement is what actually stops the
                 * program), so this needs no new propagation path. */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_text(cg, "if (!velo_gen_depth_enter()) { "
                                    "velo_cgfault_kind(velo__err, "
                                    "VELO_LANG_FAULT_GEN_DEPTH); "));
                cx_push(cg, fn, cg_gen_trace_depth_fault(cg, inner, tinst));
                cx_push(cg, fn, cx_textf(cg, "goto velo__gd%d_done; }\n", k));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_textf(cg, "velo_gen_outcome_t velo__gdo%d = ", k));
                cx_push(cg, fn, gen_name(cg, inner));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 VELO_MANGLE_JOINT_INTERNAL
                                 "step(velo__g->velo__d%d, "
                                 "velo__arena",
                                 di));
                if (cg->native_has_files) {
                    cx_push(cg, fn, cx_text(cg, ", velo__files"));
                }
                if (cg->native_has_channels) {
                    cx_push(cg, fn, cx_text(cg, ", velo__chans"));
                }
                if (cg->native_has_sockets) {
                    cx_push(cg, fn, cx_text(cg, ", velo__sockets"));
                }
                if (cg->native_has_fallible) {
                    cx_push(cg, fn, cx_text(cg, ", velo__err"));
                }
                cx_push(cg, fn, cx_text(cg, ", &"));
                cx_push(cg, fn,
                        cg_frame_bind_spelling(cg, st, st->text, st->text_len));
                if (ifallible) {
                    cx_push(cg, fn, cx_textf(cg, ", &velo__gde%d", k));
                }
                cx_push(cg, fn, cx_text(cg, ");\n"));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_text(cg, "velo_gen_depth_leave();\n"));
                {
                    char tout[24];
                    snprintf(tout, sizeof tout, "velo__gdo%d", k);
                    cx_push(cg, fn,
                            cg_gen_trace_outcome(cg, inner, tinst, tout));
                }
                cx_push(cg, fn, cx_indent(cg));
                if (ifallible) {
                    cx_push(
                        cg, fn,
                        cx_textf(cg,
                                 "switch ((int)velo__gdo%d) {\n"
                                 "case VELO_GEN_DONE: goto velo__gd%d_done;\n"
                                 "case VELO_GEN_FAILED: goto "
                                 "velo__gd%d_failed;\n"
                                 "default: break;\n"
                                 "}\n",
                                 k, k, k));
                } else {
                    cx_push(cg, fn,
                            cx_textf(
                                cg, "if (!velo__gdo%d) goto velo__gd%d_done;\n",
                                k, k));
                }
                {
                    char brk[24];
                    char cont[24];
                    snprintf(brk, sizeof brk, "gd%d_done", k);
                    snprintf(cont, sizeof cont, "gd%d_cont", k);
                    /* See the plain-generator-WHILE body_ctx above for why
                     * .parent is read only by the S0 recorder. */
                    loop_ctx_t body_ctx = {
                        .parent = lctx,
                        .brk = brk,
                        .cont = cont,
                        .domain_depth = cg->n_domain_marks,
                        .node = st,
                        .lazy = true, /* the inner instance (delegation) */
                        .gen_di = di,
                        .gen_decl = inner,
                        .gen_closes = velo_lang_gen_owes_close(inner),
                    };
                    bool need_cont = subtree_targets_this_continue(
                        st->c, st->label, st->label_len);
                    emit_gen_branch(cg, fn, gw, st->c, state, seq_ctr,
                                    &body_ctx);
                    if (need_cont) {
                        cx_push(cg, fn, cx_textf(cg, "velo__gd%d_cont:;\n", k));
                    }
                }
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_textf(cg, "goto velo__gd%d_top;\n", k));
                if (ifallible) {
                    cx_push(cg, fn, cx_textf(cg, "velo__gd%d_failed:;\n", k));
                    /* The pull's error edge: its errdefers and defers from
                     * the exit plan. */
                    /* --trace-gen: the `!` leaves the enclosing lazy
                     * levels first, the VM's emit_propagate_gen_frees. */
                    cx_push(cg, fn, cg_gen_frame_levels_end(cg, st->b));
                    const velo_ast_node_t *rec = cg_exit_rec_enter(cg, st->b);
                    cx_push(
                        cg, fn,
                        lower_exit_defers(cg, mod, cg_plan_exit(cg, st->b)));
                    cg->exit_rec_key = rec;
                    cx_push(cg, fn,
                            lower_gen_step_failed(
                                cg, cx_textf(cg, "velo__gde%d", k)));
                }
                cx_push(cg, fn, cx_textf(cg, "velo__gd%d_done:;\n", k));
                /* THE DELEGATING STATEMENT'S OWN JUMP EDGE: reached either from
                 * the depth-cap refusal above or from the inner generator's own
                 * VELO_GEN_DONE, and in BOTH cases that may or may not be a
                 * fault — a clean exhaustion of the inner generator also lands
                 * here with *velo__err untouched, and must record no site.
                 * First-wins means this is a no-op whenever the inner already
                 * claimed the site (an ordinary fault inside the delegate's own
                 * body, once it is itself positioned correctly); it is what
                 * supplies the site when there is nothing to inherit — the
                 * depth cap never ran a sub-VM to position itself in the first
                 * place. */
                emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
                continue;
            }
            /* A plain for with a yield inside: the loop's cursor is a
             * PERSISTED per-site field, so a resume mid-body picks it back up.
             * A range walks the loop var against a once-evaluated stop
             * (velo__gstop<ri>, the coop-for's once-evaluated-temp contract);
             * an indexed list/string/set walks a synthetic index
             * (velo__gidx<ri>) and binds the ELEMENT into the loop var. Which
             * one is gen_rsite_is_indexed — the same predicate the state
             * struct's field naming reads. */
            int k = ++(*seq_ctr);
            int ri = gen_dsite_index(gw->rsites, gw->nrsites, st);
            if (ri < 0) {
                cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                        "generator range site not enumerated (emitter "
                        "drift)");
                return;
            }
            bool indexed = gen_rsite_is_indexed(st);
            const velo_ast_node_t *rng = indexed ? NULL : st->b;
            if (VELO_LANG_GEN_REC_ON()) {
                gen_rec_reread(gw->gen, st, indexed);
            }
            const velo_ast_node_t *rstart = rng != NULL && rng->items.count >= 2
                                                ? rng->items.items[0]
                                                : NULL;
            const velo_ast_node_t *rstop =
                rng == NULL ? NULL
                            : rng->items.items[rng->items.count >= 2 ? 1 : 0];
            const velo_ast_node_t *rstep = rng != NULL && rng->items.count >= 3
                                               ? rng->items.items[2]
                                               : NULL;
            const bool rstep_runtime =
                rng != NULL && range_step_literal_sign(rng) == 0;
            char idxfld[40];
            snprintf(idxfld, sizeof idxfld, "velo__g->velo__gidx%d", ri);
            /* BEFORE the setup block, not inside it: the range bounds (or the
             * indexed iterable) are evaluated there and a faulted step fn must
             * leave ahead of the first. The skip sat after the START
             * assignment and a review measured the crash — a comment claiming
             * the guarantee while the code gave a weaker one, which is why a
             * comment naming the bug it catches is a claim until that exact bug
             * is planted. Mirrors emit_async_loop, whose skip precedes its own
             * setup. */
            {
                char gf_done[24];
                snprintf(gf_done, sizeof gf_done, "gf%d_done", k);
                emit_latch_skip_to(cg, fn, /*task=*/NULL, gf_done);
            }
            const char *chg =
                indexed ? cg_iter_changed_fault(ctype_of(st->b)) : NULL;
            if (indexed && for_iter_hoists(st)) {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_textf(cg, "velo__g->velo__gitr%d = ", ri));
                cx_push(cg, fn, lower_native_expr(cg, mod, st->b));
                cx_push(cg, fn, cx_text(cg, ";\n"));
                emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
            }
            if (indexed) {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_textf(cg, "%s = 0;\n", idxfld));
            }
            if (chg != NULL) {
                /* a Dict / Set loop's entry version, checked each step */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 "velo__g->velo__gver%d = velo_cgkeyed_ver((",
                                 ri));
                cx_push(cg, fn, gen_iter_read(cg, mod, st, ri));
                cx_push(cg, fn, cx_text(cg, ")->velo__index);\n"));
            }
            if (!indexed) {
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cg_frame_bind_spelling(cg, st, st->text, st->text_len));
                cx_push(cg, fn, cx_text(cg, " = "));
                if (rstart != NULL) {
                    cx_push(cg, fn, lower_native_expr(cg, mod, rstart));
                } else {
                    cx_push(cg, fn, cx_text(cg, "0"));
                }
                cx_push(cg, fn, cx_text(cg, ";\n"));
                /* The STOP evaluates ONCE, into its persisted field — the
                 * coop-for's once-evaluated-temp contract (a per-iteration
                 * re-read of a computed bound diverged from the VM's
                 * once-materialised range; a bound-side call's side effects
                 * would even multiply). */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn, cx_textf(cg, "velo__g->velo__gstop%d = ", ri));
                cx_push(cg, fn, lower_native_expr(cg, mod, rstop));
                cx_push(cg, fn, cx_text(cg, ";\n"));
                if (rstep_runtime) {
                    /* a step only the run knows: ONCE, after the bounds, and
                     * a zero one faults (the leave below takes it) */
                    char gstep[40];
                    snprintf(gstep, sizeof gstep, "velo__g->velo__gstep%d", ri);
                    cx_push(cg, fn, cx_indent(cg));
                    cx_push(cg, fn, cx_textf(cg, "%s = ", gstep));
                    cx_push(cg, fn, lower_native_expr(cg, mod, rstep));
                    cx_push(cg, fn, cx_text(cg, ";\n"));
                    cx_push(cg, fn, lower_range_step_zero_fault(cg, gstep));
                }
                /* THE RANGE BOUND IS CHECKED RIGHT AFTER IT IS EVALUATED,
                 * before the loop ever tests it: a poisoned stop can still
                 * compare as "keep looping" against the start, in which case
                 * the body's own first-statement yield would return out through
                 * its already-latched entry guard before this loop's `done`
                 * label is ever reached — the same shape emit_gen_if's
                 * identical comment names. The INDEXED shape's twin is the
                 * hoist's own fault leave; a bare name is an infallible read.
                 */
                emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
            }
            cx_push(cg, fn, cx_textf(cg, "velo__gf%d_top:;\n", k));
            cx_push(cg, fn, cx_indent(cg));
            if (indexed) {
                /* The iterable is RE-READ each iteration, exactly as the
                 * coop/park indexed loop re-reads its own — a bare name the
                 * body does not reassign (for_indexed_resumable_ok), or the
                 * frame field a non-name iterable was evaluated into
                 * (velo__gitr<ri>); the VM iterates the same live
                 * collection, so a consumer that appends between pulls is seen
                 * identically on both backends. */
                cx_push(cg, fn, cx_text(cg, "if (!("));
                if (chg != NULL) {
                    char ver[40];
                    int m =
                        snprintf(ver, sizeof ver, "velo__g->velo__gver%d", ri);
                    cx_push(cg, fn,
                            lower_iter_step_check(
                                cg, mod, st, gen_iter_read(cg, mod, st, ri),
                                cx_intern(cg, ver, (uint32_t)m)));
                }
                cx_push(cg, fn, cx_textf(cg, "%s < (", idxfld));
                cx_push(cg, fn, gen_iter_read(cg, mod, st, ri));
                cx_push(cg, fn,
                        cx_textf(cg, ")->%s)) goto velo__gf%d_done;\n",
                                 coop_for_len_field(ctype_of(st->b)), k));
                /* The element bind sits AFTER the top label so a resume
                 * re-binds it from the restored index: a string yields a fresh
                 * 1-char string (velo_cgstr_char), a list or set decodes its
                 * slot (lower_list_elem_read). */
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cg_frame_bind_spelling(cg, st, st->text, st->text_len));
                cx_push(cg, fn, cx_text(cg, " = "));
                if (ctype_of(st->b) == CT_STRING) {
                    /* bytes -> the byte as an int (type_is_bytes reader 5),
                     * str -> a 1-char str. */
                    cx_push(
                        cg, fn,
                        cx_text(cg, type_is_bytes(st->b->rtype)
                                        ? "velo_cgstr_byte_at(("
                                        : "velo_cgstr_char(velo__arena, ("));
                    cx_push(cg, fn, gen_iter_read(cg, mod, st, ri));
                    cx_push(cg, fn, cx_textf(cg, "), %s)", idxfld));
                } else {
                    cx_push(cg, fn,
                            lower_list_elem_read(cg, mod, st->b,
                                                 gen_iter_read(cg, mod, st, ri),
                                                 idxfld));
                }
                cx_push(cg, fn, cx_text(cg, ";\n"));
            } else {
                cx_push(cg, fn, cx_text(cg, "if (!("));
                emit_range_resumable_head(
                    cg, fn, rng,
                    cg_frame_bind_spelling(cg, st, st->text, st->text_len),
                    cx_textf(cg, "velo__g->velo__gstop%d", ri),
                    gen_range_step(cg, mod, rstep, rstep_runtime, ri));
                cx_push(cg, fn, cx_textf(cg, ")) goto velo__gf%d_done;\n", k));
            }
            {
                char brk[24];
                char cont[24];
                snprintf(brk, sizeof brk, "gf%d_done", k);
                snprintf(cont, sizeof cont, "gf%d_cont", k);
                /* See the plain-generator-WHILE body_ctx above for why
                 * .parent is read only by the S0 recorder. */
                loop_ctx_t body_ctx = {
                    .parent = lctx,
                    .brk = brk,
                    .cont = cont,
                    .domain_depth = cg->n_domain_marks,
                    .node = st,
                };
                bool need_cont = subtree_targets_this_continue(st->c, st->label,
                                                               st->label_len);
                emit_gen_branch(cg, fn, gw, st->c, state, seq_ctr, &body_ctx);
                if (need_cont) {
                    /* Before the advance, so a `continue` still steps the
                     * cursor (the emit_async_loop placement). */
                    cx_push(cg, fn, cx_textf(cg, "velo__gf%d_cont:;\n", k));
                }
            }
            cx_push(cg, fn, cx_indent(cg));
            if (indexed) {
                cx_push(cg, fn, cx_textf(cg, "%s += 1;\n", idxfld));
            } else {
                /* leave when the NEXT value would pass the stop in the
                 * step's direction (emit_range_resumable_next, the
                 * resumable walker's own test) -- BEFORE the advance, which
                 * would wrap on a wide span (`v += 2^62` against
                 * INT64_MAX). */
                cx_push(cg, fn, cx_text(cg, "if (!("));
                emit_range_resumable_next(
                    cg, fn, rng,
                    cg_frame_bind_spelling(cg, st, st->text, st->text_len),
                    cx_textf(cg, "velo__g->velo__gstop%d", ri),
                    gen_range_step(cg, mod, rstep, rstep_runtime, ri));
                cx_push(cg, fn, cx_textf(cg, ")) goto velo__gf%d_done;\n", k));
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cg_frame_bind_spelling(cg, st, st->text, st->text_len));
                cx_push(cg, fn, cx_text(cg, " += "));
                cx_push(cg, fn,
                        gen_range_step(cg, mod, rstep, rstep_runtime, ri));
                cx_push(cg, fn, cx_text(cg, ";\n"));
            }
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "goto velo__gf%d_top;\n", k));
            cx_push(cg, fn, cx_textf(cg, "velo__gf%d_done:;\n", k));
            emit_gen_fault_leave(cg, fn, cg->cur_fault_site);
            continue;
        }
        if (gen_subtree_has_yield(st)) {
            /* The gate admitted a yield-bearing shape this walker has no arm
             * for — the drift class. Fail loudly, never lower blindly. */
            cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                    "unsupported yield-bearing construct in a generator "
                    "body (gate/emitter drift)");
            return;
        }
        if (stmt_is_io_park(cg, mod, st)) {
            cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                    "a print or File call in a generator body cannot park "
                    "(a program with a pipe)");
            return;
        }
        if (stmt_is_bounded_send_park(cg, st)) {
            /* A bounded program's send is a PARK, and a generator's resume
             * machinery has no arm for it — the same fail-loudly net as the
             * yield drift above (an unparked bounded send would silently
             * diverge from the VM). */
            cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                    "a channel send in a generator body cannot park "
                    "(bounded-channel program)");
            return;
        }
        /* a labelled jump out of this yield-free statement
         * targets one of this walker's step loops (lower_walker_outer_jump);
         * NULL lctx at the body's top level, where none can. */
        const loop_ctx_t *saved_outer = cg->sync_outer_lctx;
        const velo_ast_node_t *saved_task = cg->sync_outer_task;
        cg->sync_outer_lctx = lctx;
        cg->sync_outer_task = NULL;
        cx_push(cg, fn, lower_native_stmt(cg, mod, st));
        cg->sync_outer_lctx = saved_outer;
        cg->sync_outer_task = saved_task;
    }
    (void)cg_exit_rec_enter(cg, block);
    if (!cg->failed && cg->n_eu_defers > velo_dmark) {
        cx_push(cg, fn,
                lower_eu_defer_bodies_down_to(cg, mod, velo_dmark,
                                              /*error_exit=*/false));
        cg->n_eu_defers = velo_dmark;
    }
    cg->exit_rec_key = velo_saved_rec;
    cg->rec_lctx = velo_saved_lctx;
    cg->cur_fault_site = velo_saved_site;
    cg->cur_fault_node = velo_saved_site_node;
}

/* The tag a poisoned sum/protocol cell carries: the struct
 * index of the sum's FIRST declared variant, so a `match` on the poison enters
 * that arm; 0 for a protocol (just the program's first struct, not necessarily
 * an implementor: a method call then hits the dispatch `default:`, which faults
 * -- a generator program is always native_has_fallible). */
static int32_t
gen_poison_cell_tag(const cg_t *cg, const struct velo_lang_type *ltype,
                    const velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *sum = sum_decl_of_type(ltype);
    if (sum == NULL && sdecl != NULL && sdecl->kind == VELO_AST_SUM_DECL) {
        sum = sdecl;
    }
    if (sum != NULL && sum->items.count > 0) {
        const velo_ast_node_t *v = sum->items.items[0];
        const velo_ast_node_t *sd =
            find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
        if (sd != NULL) {
            return struct_index(cg, sd);
        }
    }
    return 0;
}

/* THE EMITTED POISON (DEC-568-5 (a)): at resume state @p st
 * (>= 1) of generator @p gen, every local of @p all the state did NOT
 * persist (gen_kept row @p st, gen_point_keeps) is overwritten with a
 * deterministic trap value -- and so is every STALE member of a local it
 * did persist (gen_member_kept: a member of a retyped name no
 * read at its identity reaches from here) -- under an EMITTED
 * `#if !defined(NDEBUG)` guard:
 * the --emit-c text never depends on how velo itself was built
 * (emit_deterministic, the generated-file freshness gates), and every
 * harness that compiles generated C (tools/codegen_parity.cflags defines no
 * NDEBUG) runs WITH it. A local the gen plan wrongly calls dead -- an
 * under-approximated live set -- then reads the poison instead of a
 * plausible zero: an integer (and every by-value aggregate) 0xA5 bytes, so
 * a pointer is a non-canonical address that traps on its first
 * dereference; a sum/protocol cell {first variant's tag, obj 0xA5...};
 * a float a signalling NaN; a `bool` stays as declared (0: a poisoned _Bool is
 * undefined behaviour). Not at state 0, the entry: there
 * the params are restored and nothing else is assigned yet.
 *
 * HOW LOUD (the S2 soundness review, measured by a planted miss): a pointer
 * local (str, container, struct, tuple, closure) traps on its first use, and
 * so does a sum/protocol cell (a `match` enters the first
 * variant's arm and dereferences the poison `obj`); an int, a float (NaN) and
 * an enum (no member) are VALUE-level -- loud only through the output, silent
 * in a branch or comparison (a per-slot "poisoned" shadow bit was weighed and
 * NOT built: it needs an instrumented read at every identifier emission site
 * across the expression emitters, not a contained change); a missed `bool`
 * is silent by design. For those the plan's own guard is the
 * gen_plan_xcheck comparison against the VM bytecode's liveness over the
 * corpus -- which cannot see a NATIVE-only read, so a new native-only read
 * of a value-level local needs its own pin. */
static cx_node_t *
gen_poison_dead(cg_t *cg, const local_set_t *all, const gen_keep_t *keep,
                int st)
{
    cx_node_t *seq = cx_seq(cg);
    bool any = false;
    for (size_t j = 0; j < all->count; j++) {
        bool kept = gen_kept(keep, (size_t)st, j);
        /* Every member of a dead local, each at its own type --
         * and every STALE member of a kept one: a member the
         * name does not hold here (no read at its identity is reachable),
         * so a mis-resolved read of it traps like a dead local's. */
        for (int k = 1; k <= gen_nmembers(keep, j); k++) {
            if (kept && gen_member_kept(keep, (size_t)st, j, k)) {
                continue;
            }
            const struct local_ident *id = &keep->ids[j].idents[k - 1];
            cg_ctype_t lt = id->ct;
            if (lt == CT_BOOL) {
                continue;
            }
            if (!any) {
                cx_push(cg, seq, cx_text(cg, "#if !defined(NDEBUG)\n"));
                any = true;
            }
            cx_push(cg, seq, cx_indent(cg));
            if (lt == CT_FLOAT) {
                cx_push(cg, seq,
                        cx_text(cg, "    { uint64_t velo__gp = "
                                    "UINT64_C(0x7FF4A5A5A5A5A5A5); memcpy(&"));
                cx_push(cg, seq, gen_member(cg, all, j, k));
                cx_push(cg, seq, cx_text(cg, ", &velo__gp, sizeof "));
                cx_push(cg, seq, gen_member(cg, all, j, k));
                cx_push(cg, seq, cx_text(cg, "); }\n"));
            } else if (lt == CT_SUM || lt == CT_PROTOCOL) {
                /* A sum/protocol CELL: {a real variant's tag,
                 * obj = 0xA5...}. A bare 0xA5 fill gave a tag no arm
                 * matches, so a missed read fell through silently; here a
                 * `match` ENTERS the first variant's arm and a protocol call
                 * hits the dispatch default (a fault) or an implementor (a
                 * trap on the poison). */
                cx_push(cg, seq, cx_text(cg, "    "));
                cx_push(cg, seq, gen_member(cg, all, j, k));
                cx_push(cg, seq,
                        cx_textf(cg,
                                 " = (velo_cgproto){.velo__tag = %d, "
                                 ".velo__obj = (void *)(uintptr_t)UINT64_C("
                                 "0xA5A5A5A5A5A5A5A5)};\n",
                                 (int)gen_poison_cell_tag(cg, id->ltype,
                                                          id->sdecl)));
            } else {
                cx_push(cg, seq, cx_text(cg, "    memset(&"));
                cx_push(cg, seq, gen_member(cg, all, j, k));
                cx_push(cg, seq, cx_text(cg, ", 0xA5, sizeof "));
                cx_push(cg, seq, gen_member(cg, all, j, k));
                cx_push(cg, seq, cx_text(cg, ");\n"));
            }
        }
    }
    if (any) {
        cx_push(cg, seq, cx_text(cg, "#endif\n"));
    }
    return seq;
}

/* `velo_gen_<g>___I___close(velo_gen_<g>___I___t *, <threads>[, int])`'s head:
 * the prototype (@p defn false) or the definition's parameter list. */
static cx_node_t *
gen_close_head(cg_t *cg, const velo_ast_node_t *gen, bool defn)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, defn ? "static void\n" : "static void "));
    cx_push(cg, seq, gen_name(cg, gen));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "close("));
    cx_push(cg, seq, gen_name(cg, gen));
    cx_push(cg, seq,
            cx_text(cg, defn ? VELO_MANGLE_JOINT_INTERNAL "t *velo__g, "
                             : VELO_MANGLE_JOINT_INTERNAL "t *, "));
    cx_push(cg, seq, gen_step_threads(cg, defn));
    if (cg->trace_gen) {
        cx_push(cg, seq, cx_text(cg, defn ? ", int velo__why" : ", int"));
    }
    cx_push(cg, seq, cx_text(cg, defn ? ")\n{\n" : ");\n"));
    return seq;
}

/* Does point @p pt's close row emit anything natively: a defer, or an inner
 * instance that owes its own close or (--trace-gen) its `free`? */
static bool
gen_close_row_emits(const cg_t *cg, const velo_lang_gen_plan_t *plan,
                    const velo_lang_gen_point_t *pt)
{
    for (uint32_t k = 0; k < pt->nclose; k++) {
        const velo_lang_gen_close_t *c = &plan->close[pt->close_first + k];
        if (c->kind != VELO_LANG_GEN_CLOSE_INNER || c->owes || cg->trace_gen) {
            return true;
        }
    }
    return false;
}

/* RESTORE the C locals state @p st persisted (row @p st of @p keep) from
 * the instance -- the step's resume dispatch and the close function's. */
static cx_node_t *
gen_restore_kept(cg_t *cg, const local_set_t *all, const gen_keep_t *keep,
                 int st)
{
    cx_node_t *seq = cx_seq(cg);
    for (size_t j = 0; j < all->count; j++) {
        if (!gen_kept(keep, (size_t)st, j)) {
            continue;
        }
        for (int k = 1; k <= gen_nmembers(keep, j); k++) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq, gen_member(cg, all, j, k));
            cx_push(cg, seq, cx_text(cg, " = velo__g->"));
            cx_push(cg, seq, gen_member(cg, all, j, k));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    }
    return seq;
}

/* THE CLOSE FUNCTION (DEC-568-1 (b)): `velo_gen_<g>___I___close`
 * runs what abandoning an instance owes where it is suspended -- the gen
 * plan's CLOSE row of the point `velo__state` names (gen_plan.h): each
 * enclosing delegation's inner instance first, innermost first (closed when
 * it owes one, its --trace-gen `free` written), then the defers and
 * errdefers armed there, LIFO, lowered from the point's RESTORED live set
 * (S1 puts every armed defer's reads in it) with the dead locals POISONED as
 * at a resume (DEC-568-5 (a)), so a defer read the plan missed is as loud
 * here as in the step. The VM's twin is gen_close (vm.c) over the chunk's
 * close landings. Called only from an exit edge's level end
 * (cg_gen_level_end / cg_gen_walker_level_end) on an instance a VALUE pull
 * left suspended; never at exhaustion, a failure or a fault. A fault in a
 * close-time defer latches and the rest is skipped by the statements' own
 * skip model (the inner closes check the latch first). Ends at a state no
 * dispatch knows, so a second close -- and a step -- runs nothing. */
static void
emit_gen_close_fn(cg_t *cg, const velo_ast_node_t *gen,
                  const velo_lang_gen_plan_t *plan, const local_set_t *all,
                  const gen_keep_t *keep, const velo_ast_node_t **dsites,
                  int ndsites)
{
    uint16_t mod = gen->mod_id;
    cx_node_t *fn = cx_seq(cg);
    cx_push(cg, fn, gen_close_head(cg, gen, /*defn=*/true));
    cg->indent = 1;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "(void)velo__arena;\n"));
    if (cg->native_has_files) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__files;\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__sockets;\n"));
    }
    if (cg->trace_gen) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__why;\n"));
    }
    /* Every param / local, declared zeroed as in the step (a defer body may
     * bind one of its own); `(void)` because a row reads only its few. */
    for (size_t i = 0; i < all->count; i++) {
        for (int k = 1; k <= gen_nmembers(keep, i); k++) {
            const struct local_ident *id = &keep->ids[i].idents[k - 1];
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_delegate2(cg, cx_emit_native_type, mod, id->sdecl, NULL,
                                 id->ltype, (int)id->ct, NULL));
            cx_push(cg, fn, gen_member(cg, all, i, k));
            cx_push(cg, fn, cx_textf(cg, " = %s;\n", ct_zero(id->ct)));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "(void)"));
            cx_push(cg, fn, gen_member(cg, all, i, k));
            cx_push(cg, fn, cx_text(cg, ";\n"));
        }
    }
    cg->n_eu_defers = 0;
    cg->in_eu_defer_body = 0;
    cg->eu_defer_entry_loop_depth = 0;
    cg_fn_seq_saved_t fn_seq;
    cg_fn_seq_open(cg, fn, mod, &fn_seq);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "switch (velo__g->velo__state) {\n"));
    for (size_t i = 0; i < plan->n_points && !cg->failed; i++) {
        const velo_lang_gen_point_t *pt = &plan->points[i];
        if (!gen_close_row_emits(cg, plan, pt)) {
            continue;
        }
        int st = (int)pt->ordinal;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "case %d: {\n", st));
        cx_push(cg, fn, gen_restore_kept(cg, all, keep, st));
        cx_push(cg, fn, gen_poison_dead(cg, all, keep, st));
        cg->indent++;
        for (uint32_t k = 0; k < pt->nclose && !cg->failed; k++) {
            const velo_lang_gen_close_t *c = &plan->close[pt->close_first + k];
            if (c->kind != VELO_LANG_GEN_CLOSE_INNER) {
                cx_push(cg, fn,
                        lower_gen_close_defer(
                            cg, mod, c->node,
                            c->kind == VELO_LANG_GEN_CLOSE_ERRDEFER));
                continue;
            }
            int di = gen_dsite_index(dsites, ndsites, c->node);
            const velo_ast_node_t *inner =
                di >= 0 ? native_gen_lazy_callee(dsites[di]->b, NULL) : NULL;
            if (inner == NULL) {
                cg_fail(cg, c->node, VELO_CG_UNSUPPORTED,
                        "internal: a close row's inner instance is no "
                        "delegation site of the step");
                break;
            }
            if (!c->owes && !cg->trace_gen) {
                continue;
            }
            char inst[32];
            snprintf(inst, sizeof inst, "velo__g->velo__d%d", di);
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_textf(cg, "if (%s != (void *)0) { ", inst));
            if (c->owes) {
                if (cg->native_has_fallible) {
                    cx_push(cg, fn,
                            cx_text(cg, "if (*velo__err == VELO_SUCCESS) { "));
                }
                cx_push(cg, fn,
                        cg_gen_close_call(cg, inner, inst, "velo__why"));
                if (cg->native_has_fallible) {
                    cx_push(cg, fn, cx_text(cg, " }"));
                }
                cx_push(cg, fn, cx_text(cg, " "));
            }
            if (cg->trace_gen) {
                cx_push(cg, fn, cg_gen_name(cg, inner));
                cx_push(cg, fn,
                        cx_textf(cg,
                                 VELO_MANGLE_JOINT_INTERNAL
                                 "tclose(%s, velo__why); ",
                                 inst));
            }
            cx_push(cg, fn, cx_text(cg, "}\n"));
        }
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    break;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "default:\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    break;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__g->velo__state = -1;\n"));
    cg_fn_seq_close(cg, &fn_seq);
    cg->indent = 0;
    cx_push(cg, fn, cx_text(cg, "}\n\n"));
    cx_write(cg, fn);
}

static void emit_gen_machinery_planned(cg_t *cg,
                                       const velo_ast_node_t *const *gens,
                                       int ngens,
                                       velo_lang_gen_plan_t *const *plans);

/* @ref cg_gen_lazy_fits (codegen_gate_internal.h). */
bool
cg_gen_lazy_fits(const cg_t *cg)
{
    const velo_ast_node_t *gens[VELO_GEN_MAX_LAZY + 1];
    return gen_collect_lazy(cg, gens) <= VELO_GEN_MAX_LAZY;
}

/* Emit the whole lazy-generator machinery: forward typedefs, state structs,
 * step prototypes, step bodies. Nothing emits when no for-in pulls lazily. */
void
emit_native_gen_machinery(cg_t *cg)
{
    const velo_ast_node_t *gens[VELO_GEN_MAX_LAZY + 1];
    int ngens = gen_collect_lazy(cg, gens);
    if (ngens == 0) {
        return;
    }
    assert(ngens <= VELO_GEN_MAX_LAZY &&
           "program_is_native asks cg_gen_lazy_fits");
    if (ngens > VELO_GEN_MAX_LAZY) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                "too many lazily-pulled generators in one program");
        return;
    }
    /* The step protocol's OUTCOME. Emitted here rather than in a cg*.h
     * runtime header because it exists only when a generator does, and only
     * this file and lower_native_for spell it.
     *
     * THREE OUTCOMES FOR EVERY STEP, fallible or not, so there is ONE step
     * calling convention rather than two — a per-generator return type would
     * put the fallible/plain axis into the return of every call site as well
     * as into its argument list. VELO_GEN_FAILED occurs only in a fallible
     * generator's step; the shared enum costs a plain one nothing.
     *
     * DONE == 0 and VALUE == 1 keep bool truth values, so a call site
     * that ignores FAILED behaves as a bool on every non-failing stream --
     * which is why the mid-stream FAILURE parity cases are the pins that
     * matter here, not the ok-path ones. */
    /* THE GEN PLAN of every lazily-pulled generator (gen_plan.h), built once
     * while the recording check's stamps are alive: the step's state numbers
     * are its RESUME POINTS. */
    velo_lang_gen_plan_t *plans[VELO_GEN_MAX_LAZY] = {0};
    for (int gi = 0; gi < ngens && !cg->failed; gi++) {
        velo_error_code_t prc =
            velo_lang_gen_plan_create(cg->prog, gens[gi], &plans[gi]);
        if (prc != VELO_SUCCESS) {
            cg_fail(cg, gens[gi], prc,
                    "internal: the generator plan could not be built");
        }
    }
    if (!cg->failed) {
        emit_gen_machinery_planned(cg, gens, ngens, plans);
    }
    for (int gi = 0; gi < ngens; gi++) {
        velo_lang_gen_plan_destroy(plans[gi]);
    }
}

/* emit_native_gen_machinery's body once every plan is built: the outcome
 * enum, forward typedefs, state structs, step prototypes and step bodies of
 * the @p ngens generators @p gens, each with its plan in @p plans. */
static void
emit_gen_machinery_planned(cg_t *cg, const velo_ast_node_t *const *gens,
                           int ngens, velo_lang_gen_plan_t *const *plans)
{
    cx_write(cg, cx_text(cg, "typedef enum {\n"
                             "    VELO_GEN_DONE = 0,\n"
                             "    VELO_GEN_VALUE = 1,\n"
                             "    VELO_GEN_FAILED = 2\n"
                             "} velo_gen_outcome_t;\n\n"));
    /* Each generator's step locals and keep table, built ONCE (the
     * struct pass and the step pass each rebuilt them) and freed at the end. */
    local_set_t *alls = calloc((size_t)ngens + 1, sizeof *alls);
    gen_keep_t *keeps = calloc((size_t)ngens + 1, sizeof *keeps);
    if (alls == NULL || keeps == NULL) {
        free(alls);
        free(keeps);
        cg_fail(cg, gens[0], VELO_ERROR_OUT_OF_MEMORY,
                "out of memory building the generator locals");
        return;
    }
    for (int gi = 0; gi < ngens && !cg->failed; gi++) {
        const velo_ast_node_t *gen = gens[gi];
        for (size_t i = 0; i < gen->items.count; i++) {
            local_add(&alls[gi], gen->items.items[i]->text,
                      gen->items.items[i]->text_len);
        }
        collect_locals(cg, gen->mod_id, gen->b, &alls[gi]);
        (void)gen_keep_table(cg, gen, plans[gi], &alls[gi], &keeps[gi]);
    }
    /* Forward typedefs (delegation makes the structs mutually referential
     * through pointers). */
    for (int gi = 0; gi < ngens; gi++) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "typedef struct "));
        cx_push(cg, seq, gen_name(cg, gens[gi]));
        cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t "));
        cx_push(cg, seq, gen_name(cg, gens[gi]));
        cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t;\n"));
        cx_write(cg, seq);
    }
    /* State structs. */
    for (int gi = 0; gi < ngens && !cg->failed; gi++) {
        const velo_ast_node_t *gen = gens[gi];
        uint16_t mod = gen->mod_id;
        const velo_ast_node_t *dsites[VELO_GEN_MAX_DSITES + 1];
        int ndsites = 0;
        gen_collect_dsites(cg, mod, gen->b, dsites, &ndsites);
        const velo_ast_node_t *rsites[VELO_GEN_MAX_DSITES + 1];
        int nrsites = 0;
        gen_collect_rsites(cg, mod, gen->b, rsites, &nrsites);
        bool fit =
            ndsites <= VELO_GEN_MAX_DSITES && nrsites <= VELO_GEN_MAX_DSITES;
        assert(fit && "the gate asks cg_gen_sites_fit (native_gen_frame_ok)");
        if (!fit) {
            cg_fail(cg, gen, VELO_CG_UNSUPPORTED,
                    "too many yield-bearing loop sites in one generator");
            break;
        }
        /* THE MEMBERS ARE THE PLAN'S: the params (the pull
         * site fills them) and every local some resume point persists. The
         * locals and the keep table were built once, above. */
        local_set_t all = alls[gi];
        gen_keep_t keep = keeps[gi];
        cg->locals = &all;
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "\nstruct "));
        cx_push(cg, seq, gen_name(cg, gen));
        cx_push(cg, seq,
                cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                        "t {\n    int velo__state;\n"));
        if (cg->trace_gen) {
            /* --trace-gen: the instance's trace record. */
            cx_push(cg, seq, cx_text(cg, "    velo_gen_trace_t velo__tr;\n"));
        }
        for (size_t i = 0; i < all.count; i++) {
            if (!gen_keep_member(&keep, i)) {
                continue;
            }
            /* One member per identity the local is bound at. */
            for (int k = 1; k <= gen_nmembers(&keep, i); k++) {
                const struct local_ident *id = &keep.ids[i].idents[k - 1];
                cx_push(cg, seq, cx_text(cg, "    "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_type, mod, id->sdecl,
                                     NULL, id->ltype, (int)id->ct, NULL));
                cx_push(cg, seq, gen_member(cg, &all, i, k));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
        }
        for (int di = 0; di < ndsites; di++) {
            const velo_ast_node_t *inner =
                native_gen_lazy_callee(dsites[di]->b, NULL);
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq, gen_name(cg, inner));
            cx_push(
                cg, seq,
                cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "t *velo__d%d;\n", di));
        }
        for (int ri = 0; ri < nrsites; ri++) {
            /* Each yield-bearing plain-for's persisted CURSOR: a range site's
             * ONCE-evaluated stop bound (the loop var is the cursor), or an
             * indexed site's synthetic index (the loop var holds the element).
             * gen_rsite_is_indexed picks the role, and emit_gen_branch's FOR
             * arm reads the SAME predicate to pick the field it writes. */
            cx_push(cg, seq,
                    cx_textf(cg,
                             gen_rsite_is_indexed(rsites[ri])
                                 ? "    int64_t velo__gidx%d;\n"
                                 : "    int64_t velo__gstop%d;\n",
                             ri));
            if (!gen_rsite_is_indexed(rsites[ri]) &&
                range_step_literal_sign(rsites[ri]->b) == 0) {
                /* a step only the run knows, evaluated once */
                cx_push(cg, seq,
                        cx_textf(cg, "    int64_t velo__gstep%d;\n", ri));
            }
            if (for_iter_hoists(rsites[ri])) {
                /* a non-name iterable (for_iter_hoists), evaluated once into
                 * the frame */
                cx_push(cg, seq, cx_text(cg, "    "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                                     tsubst_resolve(rsites[ri]->b->rtype),
                                     (int)ctype_of(rsites[ri]->b), NULL));
                cx_push(cg, seq, cx_textf(cg, "velo__gitr%d;\n", ri));
            }
            if (gen_rsite_is_indexed(rsites[ri]) &&
                cg_iter_changed_fault(ctype_of(rsites[ri]->b)) != NULL) {
                /* a Dict / Set site's entry version (emit_gen_branch) */
                cx_push(cg, seq,
                        cx_textf(cg, "    uint64_t velo__gver%d;\n", ri));
            }
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
        cx_write(cg, seq);
        cg->locals = NULL;
    }
    /* Step prototypes. */
    for (int gi = 0; gi < ngens && !cg->failed; gi++) {
        const velo_ast_node_t *gen = gens[gi];
        const velo_ast_node_t *esd = NULL;
        const struct velo_lang_type *elt = NULL;
        cg_ctype_t ect = gen_elem_of(cg, gen, &esd, &elt);
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "static velo_gen_outcome_t "));
        cx_push(cg, seq, gen_name(cg, gen));
        cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "step("));
        cx_push(cg, seq, gen_name(cg, gen));
        cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t *, "));
        cx_push(cg, seq, gen_step_threads(cg, /*defn=*/false));
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, gen->mod_id, esd, NULL,
                             elt, (int)ect, NULL));
        cx_push(cg, seq, cx_text(cg, "*"));
        if (cg_gen_is_fallible(gen)) {
            cx_push(cg, seq, cx_text(cg, ", velo_cgproto *"));
        }
        cx_push(cg, seq, cx_text(cg, ");\n"));
        cx_write(cg, seq);
        if (plans[gi]->owes_close) {
            cx_write(cg, gen_close_head(cg, gen, /*defn=*/false));
        }
        cg_gen_trace_emit_tclose_proto(cg, gen);
    }
    cx_write(cg, cx_text(cg, "\n"));
    /* Step bodies. */
    for (int gi = 0; gi < ngens && !cg->failed; gi++) {
        const velo_ast_node_t *gen = gens[gi];
        uint16_t mod = gen->mod_id;
        const velo_ast_node_t *dsites[VELO_GEN_MAX_DSITES + 1];
        int ndsites = 0;
        gen_collect_dsites(cg, mod, gen->b, dsites, &ndsites);
        const velo_ast_node_t *rsites[VELO_GEN_MAX_DSITES + 1];
        int nrsites = 0;
        gen_collect_rsites(cg, mod, gen->b, rsites, &nrsites);
        bool fit =
            ndsites <= VELO_GEN_MAX_DSITES && nrsites <= VELO_GEN_MAX_DSITES;
        assert(fit && "the gate asks cg_gen_sites_fit (native_gen_frame_ok)");
        if (!fit) {
            cg_fail(cg, gen, VELO_CG_UNSUPPORTED,
                    "too many yield-bearing loop sites in one generator");
            break;
        }
        const velo_ast_node_t *esd = NULL;
        const struct velo_lang_type *elt = NULL;
        cg_ctype_t ect = gen_elem_of(cg, gen, &esd, &elt);
        local_set_t all = alls[gi];
        gen_keep_t keep = keeps[gi];
        cg->locals = &all;
        cg->cur_native_task = gen;
        /* The FRAME: every write and read site in the step resolves
         * a several-member local through it (cg_frame_spelling). */
        cg->frame_decl = gen;
        cg->frame_mod = mod;
        cg->in_gen_step = true;
        cg->in_gen_step_fallible = cg_gen_is_fallible(gen);
        /* Defer arming is per-function — the gen step's exhaustion arm
         * emits down to 0, which must mean THIS generator's defers (the
         * cross-function leak the async emitter's reset also prevents). */
        cg->n_eu_defers = 0;
        cg->in_eu_defer_body = 0;
        cg->eu_defer_entry_loop_depth = 0;
        cx_node_t *fn = cx_seq(cg);
        cx_push(cg, fn, cx_text(cg, "static velo_gen_outcome_t\n"));
        cx_push(cg, fn, gen_name(cg, gen));
        cx_push(cg, fn, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "step("));
        cx_push(cg, fn, gen_name(cg, gen));
        cx_push(cg, fn, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "t *velo__g, "));
        cx_push(cg, fn, gen_step_threads(cg, /*defn=*/true));
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, esd, NULL, elt,
                             (int)ect, NULL));
        cx_push(cg, fn, cx_text(cg, "*velo__out"));
        if (cg->in_gen_step_fallible) {
            cx_push(cg, fn, cx_text(cg, ", velo_cgproto *velo__gerr"));
        }
        cx_push(cg, fn, cx_text(cg, ")\n{\n"));
        cg->indent = 1;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "(void)velo__arena;\n"));
        if (cg->native_has_files) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "(void)velo__files;\n"));
        }
        if (cg->native_has_channels) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "(void)velo__chans;\n"));
        }
        if (cg->native_has_sockets) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "(void)velo__sockets;\n"));
        }
        if (cg->native_has_fallible) {
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "if (*velo__err != VELO_SUCCESS) { return "
                                "VELO_GEN_DONE; }\n"));
        }
        /* Every param/local is a C local of the step, declared ZEROED: the
         * resume dispatch below restores only what the state it resumes
         * persisted -- the params at entry (state 0), the
         * plan's set at a resume point. A local nothing restores holds the
         * ctype's zero (ct_zero, as a task's locals) -- unobservable, since
         * the checker forbids reading a local before it is assigned -- and
         * is dead at a resume point. */
        for (size_t i = 0; i < all.count; i++) {
            /* One C local per member, each zeroed at its own type. */
            for (int k = 1; k <= gen_nmembers(&keep, i); k++) {
                const struct local_ident *id = &keep.ids[i].idents[k - 1];
                cx_push(cg, fn, cx_indent(cg));
                cx_push(cg, fn,
                        cx_delegate2(cg, cx_emit_native_type, mod, id->sdecl,
                                     NULL, id->ltype, (int)id->ct, NULL));
                cx_push(cg, fn, gen_member(cg, &all, i, k));
                cx_push(cg, fn, cx_textf(cg, " = %s;\n", ct_zero(id->ct)));
            }
        }
        /* The resume dispatch — a placeholder filled after the walk (the
         * f4f61b4 pattern), one case per plan resume point; the walk's
         * count of lowered yields must equal the plan's (checked below). */
        /* the step fn's walked expressions sequence their
         * operands; temps are declared here, before the dispatch jumps. */
        cg_fn_seq_saved_t fn_seq;
        cg_fn_seq_open(cg, fn, mod, &fn_seq);
        cx_node_t *dispatch = cx_seq(cg);
        cx_push(cg, fn, dispatch);
        cx_push(cg, fn, cx_text(cg, "velo__gs0:;\n"));
        int state = 0;
        int seq_ctr = 0;
        gen_walk_t gw = {gen,    mod,     &all,      dsites, ndsites,
                         rsites, nrsites, plans[gi], &keep};
        emit_gen_branch(cg, fn, &gw, gen->b, &state, &seq_ctr, /*lctx=*/NULL);
        if (!cg->failed && (size_t)state != plans[gi]->n_points) {
            /* Every plan point lowered exactly once: a missed one would
             * dispatch to an undefined label, a twice-lowered one define
             * a label twice. */
            cg_fail(cg, gen, VELO_CG_UNSUPPORTED,
                    "internal: the generator step lowered a different number "
                    "of yields than its plan's resume points");
        }
        if (!cg->failed) {
            cx_push(cg, dispatch, cx_indent(cg));
            cx_push(cg, dispatch,
                    cx_text(cg, "switch (velo__g->velo__state) {\n"));
            for (int st = 0; st <= state; st++) { /* 0 = entry, 1..N */
                cx_push(cg, dispatch, cx_indent(cg));
                cx_push(cg, dispatch, cx_textf(cg, "case %d:\n", st));
                /* RESTORE what state @c st persisted: row st of the keep
                 * table (the params at entry), the YIELD arm's own set. */
                cx_push(cg, dispatch, gen_restore_kept(cg, &all, &keep, st));
                if (st > 0) {
                    /* ... and poison what it did not (DEC-568-5 (a)). */
                    cx_push(cg, dispatch, gen_poison_dead(cg, &all, &keep, st));
                }
                cx_push(cg, dispatch, cx_indent(cg));
                cx_push(cg, dispatch,
                        cx_textf(cg, "    goto velo__gs%d;\n", st));
            }
            cx_push(cg, dispatch, cx_indent(cg));
            cx_push(cg, dispatch, cx_text(cg, "default:\n"));
            cx_push(cg, dispatch, cx_indent(cg));
            cx_push(cg, dispatch, cx_text(cg, "    return VELO_GEN_DONE;\n"));
            cx_push(cg, dispatch, cx_indent(cg));
            cx_push(cg, dispatch, cx_text(cg, "}\n"));
        }
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "return VELO_GEN_DONE;\n"));
        cg_fn_seq_close(cg, &fn_seq);
        cg->indent = 0;
        cx_push(cg, fn, cx_text(cg, "}\n\n"));
        cx_write(cg, fn);
        if (plans[gi]->owes_close && !cg->failed) {
            emit_gen_close_fn(cg, gen, plans[gi], &all, &keep, dsites, ndsites);
        }
        cg->locals = NULL;
        cg->cur_native_task = NULL;
        cg->frame_decl = NULL;
        cg->in_gen_step = false;
        cg->in_gen_step_fallible = false;
        if (cg->trace_gen && !cg->failed) {
            /* --trace-gen: this generator's close, over its delegation
             * slots (the struct's velo__d<i>, in the same order). */
            const velo_ast_node_t *inners[VELO_GEN_MAX_DSITES + 1];
            for (int di = 0; di < ndsites; di++) {
                inners[di] = native_gen_lazy_callee(dsites[di]->b, NULL);
            }
            cg_gen_trace_emit_tclose(cg, gen, inners, ndsites);
        }
    }
    for (int gi = 0; gi < ngens; gi++) {
        free(keeps[gi].v);
        free(keeps[gi].ids);
        free(keeps[gi].mv);
        local_set_free(&alls[gi]);
    }
    free(keeps);
    free(alls);
}
