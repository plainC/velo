/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_annot_reach.c
 * @brief Checker: the task-boundary reach walks.
 *
 * The one type walk behind tc_type_reaches_tls_conn / _chan / _task_bound /
 * _func and tc_type_cross_refused, the deferred-reach records for generic
 * implementors and variants, and the cross-refusal reasons.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/crossing.h" /* the member column (tc_type_cross_refused) */
#include "velo/lang/meta.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"

/* tc_type_reaches_tls_conn's, tc_type_reaches_chan's,
 * tc_type_reaches_task_bound's, tc_type_reaches_func's AND
 * tc_type_cross_refused's walk (one walk, one leaf test per
 * question -- @p q's leaf picks a TlsConn, a `Chan`, anything no task
 * boundary copies, a function value, or a member the crossing table's member
 * column refuses on @p q's edge, reach_leaf_t; the leaf that answered is
 * left in @p q's `hit`). @p seen / @p
 * nseen are the struct, sum and protocol decls already on the path (a recursive
 * struct terminates), and @p q's done set the ones already answered false (a
 * decl is walked once per walk); a walk deeper than TLS_REACH_DEPTH answers
 * true -- the conservative side, a refusal. A `Chan` is a leaf: its own element
 * is not walked (a channel IS the hit).
 *
 * A GENERIC protocol implementor / sum variant is open to instances the first,
 * recording check cannot enumerate: the first walk reads its declaration (a
 * type variable is never a hit) and sets @p q's `open`; the caller then
 * defers the question (tc_defer_reach), and tc_check_deferred_reach re-asks
 * it with @p inst set: every RECORDED instance of such a decl is walked
 * instead of the declaration. */
#define TLS_REACH_DEPTH 32

/* The leaf a tls_reach walk looks for (one walk, one test per leaf). */
typedef enum {
    REACH_TLS,          /* a TlsConn extern handle */
    REACH_CHAN,         /* a handle the minting task's channel pool owns: a
                         * Chan, a shared Dict, a shared Set */
    REACH_SHARED,       /* a shared Dict or a shared Set */
    REACH_TASK_BOUND,   /* anything no task boundary copies: a Chan, a
                         * Socket, a File, a Future, a TlsConn, a shared
                         * collection */
    REACH_FUNC,         /* a function value: a channel element
                         * may not hold one at any depth (the E7 cell) */
    REACH_CROSS_MEMBER, /* a member whose MEMBER cell on the query's edge
                         * REFUSES (crossing.h
                         * velo_lang_crossing_member) */
    REACH_CHAN_MEMBER,  /* a `Chan` (whose element is the query's
                         * `target`, when set): the one walk that enters a
                         * channel's element */
    REACH_NOCOPY,       /* a struct marked `@nocopy` (meta.h
                         * VELO_LANG_META_NOCOPY) */
} reach_leaf_t;

/* A struct, sum or protocol (its instance, for a generic) whose walk already
 * answered false in this walk. */
typedef struct {
    const velo_ast_node_t *decl;
    type_t t;
} reach_done_t;

/* One walk's question: the leaf, the edge a REACH_CROSS_MEMBER leaf reads,
 * and (out) the type that answered -- TY_ANY when the walk answered for a
 * reason of its own (too deep, an unresolvable variant, unknown instances). */
typedef struct {
    reach_leaf_t leaf;
    velo_lang_cross_edge_t edge;
    type_t hit;
    bool open; /* the walk met a generic implementor / variant (see above) */
    /* The INSTANCE beside each `seen` decl (inst_type_same): a generic decl
     * met again as another instance walks only its type arguments
     * (`Box[Box[File]]`, polymorphic recursion). */
    const type_t *seen_t[TLS_REACH_DEPTH]; /* the visiting frame's own `t`:
                                            * live while it is on the path */
    /* The decls whose walk answered false, so a decl met again on another
     * path is not walked again (without it a graph of structs holding each
     * other is walked once per PATH). A false is final: the walk stops at
     * its first hit, and a branch cut short by an ancestor on the path is
     * decided by that ancestor's own walk. Owned by the walk; reach_run
     * frees it. */
    reach_done_t *done;
    int ndone;
    int done_cap;
    /* Why a TY_ANY hit answered (a static string; NULL otherwise) and the
     * sum variant it names, if any: published by reach_run. */
    const char *why;
    const velo_ast_node_t *why_node;
    const type_t *target; /* REACH_CHAN_MEMBER's element type, or NULL */
} reach_q_t;

/* The walk gives up on @p q for a reason of its own: a TY_ANY hit, which
 * refuses (the conservative side). Always true. */
static bool
reach_give_up(reach_q_t *q, const char *why, const velo_ast_node_t *node)
{
    q->hit = scalar(TY_ANY);
    q->why = why;
    q->why_node = node;
    return true;
}

static bool
reach_is_done(const reach_q_t *q, const velo_ast_node_t *d, const type_t *t)
{
    for (int i = 0; i < q->ndone; i++) {
        if (q->done[i].decl == d &&
            (d->c == NULL || inst_type_same(&q->done[i].t, t))) {
            return true;
        }
    }
    return false;
}

/* Record @p d (at instance @p t) as answered false; out of memory only
 * forgets it (a later visit walks it again). */
static void
reach_mark_done(reach_q_t *q, const velo_ast_node_t *d, type_t t)
{
    if (q->ndone == q->done_cap) {
        int cap = q->done_cap == 0 ? 16 : q->done_cap * 2;
        reach_done_t *grown = realloc(q->done, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        q->done = grown;
        q->done_cap = cap;
    }
    if (q->ndone < 0 || q->ndone >= q->done_cap) {
        return;
    }
    q->done[q->ndone++] = (reach_done_t){d, t};
}

static bool
reach_leaf_test(tc_t *tc, type_t t, const reach_q_t *q)
{
    switch (q->leaf) {
    case REACH_CHAN:
        return t.kind == TY_CHAN || tc_kind_is_shared(t.kind) ||
               t.kind == TY_SERVED_DICT;
    case REACH_SHARED:
        return tc_kind_is_shared(t.kind) || t.kind == TY_SERVED_DICT;
    case REACH_TASK_BOUND:
        if (t.kind == TY_CHAN || t.kind == TY_SOCKET || t.kind == TY_FILE ||
            t.kind == TY_FUTURE || tc_kind_is_shared(t.kind) ||
            t.kind == TY_SERVED_DICT) {
            return true;
        }
        return tc_type_is_extern_handle(t, "velo_tls_conn_t *");
    case REACH_TLS:
        return tc_type_is_extern_handle(t, "velo_tls_conn_t *");
    case REACH_FUNC:
        return t.kind == TY_FUNC;
    case REACH_CROSS_MEMBER:
        return velo_lang_crossing_member(q->edge, tc_cross_row_of(t)).mode ==
               VELO_LANG_CROSS_MODE_REFUSE;
    case REACH_CHAN_MEMBER:
        return t.kind == TY_CHAN &&
               (q->target == NULL ||
                (t.elem != NULL && inst_type_same(t.elem, q->target)));
    case REACH_NOCOPY:
        return t.kind == TY_STRUCT && velo_lang_meta_nocopy(t.sdecl);
    }
    return false;
}

/* The error half of fallible @p t as a walkable type: its error STRUCT, or
 * the synthesized SUM over several. */
static type_t
errunion_error_type(tc_t *tc, type_t t)
{
    if (t.sdecl->kind == VELO_AST_STRUCT_DECL) {
        return struct_self_type(tc, t.sdecl);
    }
    type_t s = scalar(TY_SUM);
    s.sdecl = t.sdecl;
    return s;
}

static bool
reach_leaf_hit(tc_t *tc, type_t t, reach_q_t *q)
{
    if (reach_leaf_test(tc, t, q)) {
        q->hit = t;
        return true;
    }
    return false;
}

static bool tls_reach(tc_t *tc, type_t t, const velo_ast_node_t **seen,
                      int nseen, bool inst, reach_q_t *q);

/* Every recorded instance of generic @p d walked as the open set an
 * @p inst walk reads in place of the declaration. */
static bool
reach_instances(tc_t *tc, const velo_ast_node_t *d,
                const velo_ast_node_t **seen, int nseen, reach_q_t *q)
{
    if (tc->struct_insts_oom) {
        /* instances unknown: refuse rather than admit */
        return reach_give_up(q,
                             "the checker ran out of memory recording the "
                             "instances of a generic type inside it",
                             NULL);
    }
    for (int k = tc_struct_inst_first(tc, d); k >= 0;
         k = tc->struct_insts[k].next_of_decl) {
        const tc_struct_inst_t *in = &tc->struct_insts[k];
        type_t it = struct_type(d);
        if (in->ntuple >= 1) {
            it.elem = elem_ptr(tc, in->tuple[0]);
        }
        if (in->ntuple >= 2) {
            it.key = elem_ptr(tc, in->tuple[1]);
        }
        if (tls_reach(tc, it, seen, nseen, true, q)) {
            return true;
        }
    }
    return false;
}

/* One implementor / variant struct @p it of the open set under @p t's decl. */
static bool
reach_member(tc_t *tc, const velo_ast_node_t *it, const velo_ast_node_t **seen,
             int nseen, bool inst, reach_q_t *q)
{
    if (it->c == NULL) {
        return tls_reach(tc, struct_self_type(tc, it), seen, nseen, inst, q);
    }
    if (inst) {
        return reach_instances(tc, it, seen, nseen, q);
    }
    q->open = true;
    return tls_reach(tc, struct_self_type(tc, it), seen, nseen, false, q);
}

/* seen_t holds frame addresses that are read only while the frame is live. */
/* NOLINTBEGIN(clang-analyzer-core.StackAddressEscape) */
static bool
tls_reach(tc_t *tc, type_t t, const velo_ast_node_t **seen, int nseen,
          bool inst, reach_q_t *q)
{
    if (reach_leaf_hit(tc, t, q)) {
        return true;
    }
    if (nseen >= TLS_REACH_DEPTH) {
        return reach_give_up(q,
                             "it nests structs, sums or protocols deeper "
                             "than the checker's walk bound",
                             NULL);
    }
    switch (t.kind) {
    case TY_LIST:
    case TY_SET:
    case TY_DICT:
    case TY_ERRUNION:
    case TY_TUPLE:
    case TY_FUTURE:
    case TY_OPTIONAL:
        if (t.elem != NULL && tls_reach(tc, *t.elem, seen, nseen, inst, q)) {
            return true;
        }
        if (t.kind == TY_DICT && t.key != NULL &&
            tls_reach(tc, *t.key, seen, nseen, inst, q)) {
            return true;
        }
        if (t.kind == TY_ERRUNION && t.sdecl != NULL &&
            tls_reach(tc, errunion_error_type(tc, t), seen, nseen, inst, q)) {
            return true; /* the ERROR half: an error struct may hold one too
                          * */
        }
        if (t.kind == TY_TUPLE && t.elems != NULL) {
            for (uint32_t i = 0; i < t.nelems; i++) {
                if (t.elems[i] != NULL &&
                    tls_reach(tc, *t.elems[i], seen, nseen, inst, q)) {
                    return true;
                }
            }
        }
        return false;
    case TY_CHAN:
        /* Only the channel-member walk looks past a channel: a value of the
         * element rides its slots, so what it reaches the channel holds. */
        if (q->leaf != REACH_CHAN_MEMBER) {
            return false;
        }
        return (t.elem != NULL &&
                tls_reach(tc, *t.elem, seen, nseen, inst, q)) ||
               (t.key != NULL && tls_reach(tc, *t.key, seen, nseen, inst, q));
    case TY_VAR:
        return false;
    case TY_STRUCT:
    case TY_SUM:
    case TY_PROTOCOL:
        break;
    default:
        return false;
    }
    const velo_ast_node_t *d = t.sdecl;
    if (d == NULL) {
        return false;
    }
    for (int i = 0; i < nseen; i++) {
        if (seen[i] != d) {
            continue;
        }
        if (d->c == NULL || inst_type_same(q->seen_t[i], &t)) {
            return false; /* already on the path: its other edges decide */
        }
        /* The same GENERIC decl again as a DIFFERENT instance (`Box[Box[
         * File]]`, polymorphic recursion `R[T]` holding `List[R[Box[T]]]`):
         * its fields' own leaves were walked at the first visit, so the only
         * new leaves are the ones its type ARGUMENTS reach -- walk those
         * (finite) and not the fields again (re-walking
         * diverged to TLS_REACH_DEPTH and refused a working program). */
        return (t.elem != NULL &&
                tls_reach(tc, *t.elem, seen, nseen, inst, q)) ||
               (t.key != NULL && tls_reach(tc, *t.key, seen, nseen, inst, q));
    }
    if (reach_is_done(q, d, &t)) {
        return false;
    }
    seen[nseen] = d;
    q->seen_t[nseen] = &t;
    if (t.kind == TY_PROTOCOL &&
        (q->leaf == REACH_CROSS_MEMBER || q->leaf == REACH_CHAN_MEMBER)) {
        /* The crossing walk does not enumerate a PROTOCOL's implementors:
         * the set is OPEN -- every struct in the program that
         * satisfies it -- so one Chan-holding implementor anywhere would
         * refuse an unrelated channel or await type (the stdlib's
         * `Chan[Request, Response]`, whose `Response.source` is a
         * ChunkSource a program may implement over a channel). A SUM's
         * variants are the type's own closed list and are walked. A
         * refused member behind a protocol stays the VM's run-time refusal
         * (not a belt there: vm.c lang_value_deepcopy's dyn count). The
         * channel-member walk skips it on the same ground: a channel
         * element's copy refuses a Chan behind a protocol at run time (the
         * VM) or declines it (native), so no counted reference forms
         * through one. */
        return false;
    }
    if (t.kind == TY_PROTOCOL) {
        /* The implementors are CLOSED here: the checker holds the whole
         * merged program, so walk every struct that satisfies the protocol
         * (the predicate that admits a struct as a protocol value). */
        const velo_ast_node_t *prog = tc->program;
        if (prog == NULL) {
            /* nothing to enumerate: refuse */
            return reach_give_up(q,
                                 "the checker has no program to enumerate "
                                 "a protocol's implementors from",
                                 NULL);
        }
        for (size_t i = 0; i < prog->items.count; i++) {
            const velo_ast_node_t *it = prog->items.items[i];
            if (it == NULL || it->kind != VELO_AST_STRUCT_DECL ||
                !struct_satisfies_protocol(it, d)) {
                continue;
            }
            if (reach_member(tc, it, seen, nseen + 1, inst, q)) {
                return true;
            }
        }
        reach_mark_done(q, d, t);
        return false;
    }
    if (t.kind == TY_SUM) {
        if (d->kind != VELO_AST_SUM_DECL) {
            return false;
        }
        for (size_t i = 0; i < d->items.count; i++) {
            /* A variant is a struct NAME: the declaration the sum variant
             * pass resolved it to (an imported variant names a struct of
             * another module), else looked up in the sum's own module --
             * not an annotation, which would report "expected a type". */
            const velo_ast_node_t *v = d->items.items[i];
            const velo_ast_node_t *vd =
                v->named_decl != NULL &&
                        v->named_decl->kind == VELO_AST_STRUCT_DECL
                    ? v->named_decl
                    : module_member_struct(tc, (int)v->mod_id, v->text,
                                           v->text_len);
            if (vd == NULL) {
                /* unresolvable: refuse rather than admit */
                return reach_give_up(q, "a sum inside it has a variant", v);
            }
            if (reach_member(tc, vd, seen, nseen + 1, inst, q)) {
                return true;
            }
        }
        reach_mark_done(q, d, t);
        return false;
    }
    velo_lang_meta_extern_t ext;
    if (d->kind != VELO_AST_STRUCT_DECL ||
        velo_lang_meta_extern(d, &ext, NULL) == VELO_SUCCESS) {
        return false; /* another @extern handle: opaque, nothing inside */
    }
    /* A binding table only for a GENERIC struct (its type params in d->c);
     * a plain struct's fields need no substitution. */
    tvar_binding_t *b = NULL;
    int nb = 0;
    if (d->c != NULL) {
        b = tc_bindings_push(tc);
        if (b == NULL) {
            /* pool exhausted: refuse rather than admit unseen */
            return reach_give_up(q,
                                 "the checker ran out of memory walking a "
                                 "generic type inside it",
                                 NULL);
        }
        nb = struct_instance_bindings(&t, b);
    }
    bool hit = false;
    for (size_t i = 0; i < d->items.count && !hit; i++) {
        const velo_ast_node_t *f = d->items.items[i];
        if (f == NULL || f->kind != VELO_AST_FIELD) {
            continue;
        }
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = d->c;
        type_t ft = tc_field_type(tc, f);
        tc->tparam_scope = saved;
        if (b != NULL) {
            ft = subst(tc, ft, b, nb);
        }
        hit = tls_reach(tc, ft, seen, nseen + 1, inst, q);
    }
    if (b != NULL) {
        tc_bindings_pop(tc);
    }
    if (!hit) {
        reach_mark_done(q, d, t);
    }
    return hit;
}
/* NOLINTEND(clang-analyzer-core.StackAddressEscape) */

/* One whole walk of @p t for @p q, freeing the walk's done set. */
static bool
reach_run(tc_t *tc, type_t t, bool inst, reach_q_t *q)
{
    const velo_ast_node_t *seen[TLS_REACH_DEPTH];
    bool r = tls_reach(tc, t, seen, 0, inst, q);
    tc->cross_any_why = r ? q->why : NULL;
    tc->cross_any_node = r ? q->why_node : NULL;
    free(q->done);
    q->done = NULL;
    q->ndone = 0;
    q->done_cap = 0;
    return r;
}

/* The first-pass walks: @p open (may be NULL) is set when the walk met a
 * generic implementor / variant, i.e. when the answer false is not final. */
static bool
reach_first(tc_t *tc, type_t t, reach_leaf_t leaf, bool *open)
{
    reach_q_t q = {leaf, VELO_LANG_CROSS_SPAWN_ARG, scalar(TY_ANY), false, {0}};
    bool r = reach_run(tc, t, false, &q);
    if (open != NULL && q.open) {
        *open = true;
    }
    return r;
}

bool
tc_type_reaches_tls_conn(tc_t *tc, type_t t, bool *open)
{
    return reach_first(tc, t, REACH_TLS, open);
}

bool
tc_type_reaches_chan(tc_t *tc, type_t t, bool *open)
{
    return reach_first(tc, t, REACH_CHAN, open);
}

bool
tc_type_reaches_shared(tc_t *tc, type_t t)
{
    bool open = false;
    return reach_first(tc, t, REACH_SHARED, &open);
}

bool
tc_type_reaches_task_bound(tc_t *tc, type_t t, bool *open)
{
    return reach_first(tc, t, REACH_TASK_BOUND, open);
}

bool
tc_type_reaches_func(tc_t *tc, type_t t, bool *open)
{
    return reach_first(tc, t, REACH_FUNC, open);
}

/* @ref tc_type_reaches_nocopy (typecheck_internal.h). */
bool
tc_type_reaches_nocopy(tc_t *tc, type_t t, type_t *hit, bool *open)
{
    *hit = t;
    if (tc->nocopy_any == 0) {
        tc->nocopy_any = 1;
        for (int i = 0; i < tc->nstructs; i++) {
            if (velo_lang_meta_nocopy(tc->structs[i])) {
                tc->nocopy_any = 2;
                break;
            }
        }
    }
    if (tc->nocopy_any == 1) {
        return false; /* nothing to reach: no walk, so no give-up either */
    }
    reach_q_t q = {
        REACH_NOCOPY, VELO_LANG_CROSS_SPAWN_ARG, scalar(TY_ANY), false, {0}};
    bool r = reach_run(tc, t, false, &q);
    if (open != NULL && q.open) {
        *open = true;
    }
    *hit = q.hit;
    return r;
}

/* @ref tc_type_chan_member (typecheck_internal.h). */
bool
tc_type_chan_member(tc_t *tc, type_t t, const type_t *elem_of, type_t *hit)
{
    reach_q_t q = {REACH_CHAN_MEMBER,
                   VELO_LANG_CROSS_CHAN_ELEM,
                   scalar(TY_ANY),
                   false,
                   {0}};
    q.target = elem_of;
    bool r = reach_run(tc, t, false, &q);
    *hit = q.hit;
    return r;
}

static void
defer_record(tc_t *tc, tc_deferred_reach_t e)
{
    if (tc->quiet || tc->failed) {
        return; /* the real pass re-checks the body and asks again */
    }
    for (int i = 0; i < tc->ndeferred_reach; i++) {
        const tc_deferred_reach_t *d = &tc->deferred_reach[i];
        if (d->at == e.at && d->site == e.site && d->edge == e.edge &&
            inst_type_same(&d->t, &e.t)) {
            return; /* a loop body checked again */
        }
    }
    if (tc->ndeferred_reach == tc->deferred_reach_cap) {
        int newcap =
            tc->deferred_reach_cap == 0 ? 16 : tc->deferred_reach_cap * 2;
        tc_deferred_reach_t *grown =
            realloc(tc->deferred_reach, (size_t)newcap * sizeof *grown);
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, e.at, "out of memory");
            return;
        }
        tc->deferred_reach = grown;
        tc->deferred_reach_cap = newcap;
    }
    if (tc->ndeferred_reach < 0 ||
        tc->ndeferred_reach >= tc->deferred_reach_cap) {
        return;
    }
    e.mod = tc->cur_mod;
    tc->deferred_reach[tc->ndeferred_reach++] = e;
}

static bool cross_walk(tc_t *tc, type_t t, velo_lang_cross_edge_t edge,
                       type_t *hit, bool inst, bool *open);

void
tc_defer_reach(tc_t *tc, tc_reach_site_t site, type_t t, type_t shown,
               const velo_ast_node_t *at)
{
    defer_record(tc, (tc_deferred_reach_t){
                         .site = site, .t = t, .shown = shown, .at = at});
}

static void
tc_defer_cross(tc_t *tc, velo_lang_cross_edge_t edge, type_t t,
               const velo_ast_node_t *at)
{
    defer_record(tc, (tc_deferred_reach_t){.site = TC_REACH_CROSS,
                                           .t = t,
                                           .shown = t,
                                           .at = at,
                                           .edge = edge});
}

/* The post-fixpoint walk: generic implementors / variants read as their
 * recorded instances. */
static bool
reach_inst(tc_t *tc, type_t t, reach_leaf_t leaf)
{
    reach_q_t q = {leaf, VELO_LANG_CROSS_SPAWN_ARG, scalar(TY_ANY), false, {0}};
    return reach_run(tc, t, true, &q);
}

/* Does a deferred @p site's type @p t reach a leaf the site refuses? */
static bool
site_reaches(tc_t *tc, tc_reach_site_t site, type_t t)
{
    switch (site) {
    case TC_REACH_SPAWN_RESULT:
        return reach_inst(tc, t, REACH_CHAN) || reach_inst(tc, t, REACH_TLS);
    case TC_REACH_CHAN_ELEM:
        return reach_inst(tc, t, REACH_TLS);
    case TC_REACH_CHAN_FUNC:
        return reach_inst(tc, t, REACH_FUNC);
    case TC_REACH_AWAIT:
        return reach_inst(tc, t, REACH_CHAN);
    case TC_REACH_LAMBDA_CAPTURE:
        return reach_inst(tc, t, REACH_TASK_BOUND);
    case TC_REACH_COPY:
        return reach_inst(tc, t, REACH_NOCOPY);
    case TC_REACH_CROSS:
        return false; /* asked by tc_check_deferred_reach (needs the hit) */
    }
    return false;
}

void
tc_check_deferred_reach(tc_t *tc)
{
    for (int i = 0; i < tc->ndeferred_reach && !tc->failed; i++) {
        const tc_deferred_reach_t *e = &tc->deferred_reach[i];
        type_t hit = e->t;
        bool refused = e->site == TC_REACH_CROSS
                           ? cross_walk(tc, e->t, e->edge, &hit, true, NULL)
                           : site_reaches(tc, e->site, e->t);
        if (!refused) {
            continue;
        }
        uint16_t saved_mod = tc->cur_mod;
        tc->cur_mod = e->mod;
        if (e->site == TC_REACH_CROSS) {
            tc_cross_fail(tc, e->edge, e->shown, hit, e->at);
        } else {
            tc_reach_fail(tc, e->site, e->shown, e->at);
        }
        tc->cur_mod = saved_mod;
    }
}

/* @ref tc_cross_refuse_why (typecheck_internal.h). */
const char *
tc_cross_refuse_why(type_t hit, velo_lang_cross_edge_t edge)
{
    bool chan = edge == VELO_LANG_CROSS_CHAN_ELEM;
    if (hit.kind == TY_ANY) {
        /* the walk's own refusal: tc_cross_fail names the cause */
        return "the checker could not prove that everything inside it "
               "can be copied or sent";
    }
    if (edge == VELO_LANG_CROSS_DEEPCOPY) {
        /* the DEEPCOPY edge refuses only a single-owner handle
         * (its Chan / future members are shared, crossing.c). */
        return hit.kind == TY_SOCKET
                   ? "it holds a Socket, a single-owner handle no copy can "
                     "duplicate -- copy the other members by hand"
                   : "it holds a File, a single-owner handle no copy can "
                     "duplicate -- copy the other members by hand";
    }
    if (edge == VELO_LANG_CROSS_SPAWN_ARG &&
        (hit.kind == TY_FILE || hit.kind == TY_SOCKET)) {
        /* only a BARE handle argument moves into the child; one
         * held inside a copied argument has no nested move. */
        return hit.kind == TY_FILE
                   ? "it holds a File; only a bare `File` argument moves "
                     "(gitea #741)"
                   : "it holds a Socket; only a bare `Socket` argument "
                     "moves (gitea #741)";
    }
    switch (hit.kind) {
    case TY_FILE:
        return chan ? "it holds a File, a single-owner handle no task "
                      "boundary copies (gitea #713) -- pass it to a spawned "
                      "task as an argument instead"
                    : "a File is a single-owner handle with no move out of "
                      "a finishing task (gitea #713) -- open it in the "
                      "awaiting task, or call without `spawn`";
    case TY_SOCKET:
        return chan ? "it holds a Socket, a single-owner handle no task "
                      "boundary copies (gitea #713) -- pass it to a spawned "
                      "task as an argument instead"
                    : "a Socket inside it has no move out of a finishing "
                      "task (gitea #713): only a bare `Socket` or "
                      "`Socket ! E` result moves -- return the Socket itself";
    case TY_FUTURE:
        return chan ? "it holds a future, which belongs to the task that "
                      "spawned it (gitea #713)"
                    : "a future belongs to the task that spawned it (gitea "
                      "#713) -- await it in the child and return its result";
    case TY_CHAN:
        return chan ? "it holds a channel, which dies with its minting task "
                      "(gitea #713, docs/channel-lifetime.md)"
                    : "it carries a channel, which dies with its minting "
                      "task (docs/channel-lifetime.md)";
    case TY_FUNC:
        return "it holds a function value, which does not cross a channel "
               "(gitea #567 DEC-567-4)";
    case TY_SHARED_DICT:
    case TY_SHARED_SET:
    case TY_SHARED_LIST:
    case TY_SERVED_DICT:
        return chan ? "it holds a shared collection, which its minting "
                      "task owns -- pass it to a spawned task as an argument"
                    : "it carries a shared collection, which dies with its "
                      "minting task -- mint it in the awaiting task and pass "
                      "it in";
    default:
        return "a value inside it cannot cross a task boundary (gitea #713)";
    }
}

/* tc_type_cross_refused's walk; @p inst as tls_reach's, @p open (may be NULL)
 * set when a generic variant / implementor left the answer open. */
static bool
cross_walk(tc_t *tc, type_t t, velo_lang_cross_edge_t edge, type_t *hit,
           bool inst, bool *open)
{
    *hit = t;
    tc->cross_any_why = NULL;
    tc->cross_any_node = NULL;
    velo_lang_crossing_t c = velo_lang_crossing(edge, tc_cross_row_of(t));
    if (c.mode == VELO_LANG_CROSS_MODE_REFUSE) {
        return true; /* the value itself: the edge's own cell */
    }
    if (t.kind == TY_ERRUNION && t.elem != NULL) {
        /* A fallible value crosses as its ok half does: a `Socket ! E`
         * result MOVES its Socket, a `File ! E` is refused as
         * a File is. The ERROR half is a deep-copied error struct (or sum)
         * whose fields may hold anything (`xs: List[File]`): its members
         * are walked like any copied value's. */
        if (cross_walk(tc, *t.elem, edge, hit, inst, open)) {
            return true;
        }
        if (t.sdecl == NULL) {
            return false;
        }
        reach_q_t eq = {REACH_CROSS_MEMBER, edge, scalar(TY_ANY), false, {0}};
        bool r = reach_run(tc, errunion_error_type(tc, t), inst, &eq);
        if (open != NULL && eq.open) {
            *open = true;
        }
        if (r) {
            *hit = eq.hit;
        }
        return r;
    }
    if (c.mode != VELO_LANG_CROSS_MODE_COPY) {
        return false; /* shared, moved or borrowed whole: no member copy */
    }
    /* The value is deep-copied, so every member rides that copy: the reach
     * walk. The top is a COPY row, whose member cell copies too, so the
     * walk's first leaf test never answers for the top itself. */
    reach_q_t q = {REACH_CROSS_MEMBER, edge, scalar(TY_ANY), false, {0}};
    bool r = reach_run(tc, t, inst, &q);
    if (open != NULL && q.open) {
        *open = true;
    }
    if (r) {
        *hit = q.hit;
    }
    return r;
}

/* @ref tc_type_cross_refused (typecheck_internal.h). */
bool
tc_type_cross_refused(tc_t *tc, type_t t, velo_lang_cross_edge_t edge,
                      type_t *hit, const velo_ast_node_t *at)
{
    bool open = false;
    if (cross_walk(tc, t, edge, hit, false, &open)) {
        return true;
    }
    if (open) {
        tc_defer_cross(tc, edge, t, at);
    }
    return false;
}

/* @ref tc_reach_gave_up (typecheck_internal.h). */
bool
tc_reach_gave_up(const tc_t *tc, char *buf, size_t bufsz)
{
    if (tc->cross_any_why == NULL) {
        return false;
    }
    const velo_ast_node_t *v = tc->cross_any_node;
    if (v != NULL) {
        snprintf(buf, bufsz,
                 "%s '%.*s' that names no struct of its module, so the "
                 "checker cannot tell what it holds",
                 tc->cross_any_why, (int)v->text_len, v->text);
    } else {
        snprintf(buf, bufsz,
                 "%s, so it is refused rather than admitted unchecked",
                 tc->cross_any_why);
    }
    return true;
}

/* @ref tc_cross_fail (typecheck_internal.h). */
void
tc_cross_fail(tc_t *tc, velo_lang_cross_edge_t edge, type_t shown, type_t hit,
              const velo_ast_node_t *at)
{
    const char *why = tc_cross_refuse_why(hit, edge);
    char any[256];
    if (hit.kind == TY_ANY && tc_reach_gave_up(tc, any, sizeof any)) {
        why = any;
    }
    switch (edge) {
    case VELO_LANG_CROSS_AWAIT_RESULT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "cannot await %s: %s", tn(shown),
                why);
        break;
    case VELO_LANG_CROSS_SELECT_CAPTURE:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a select case cannot capture %s: %s", tn(shown), why);
        break;
    case VELO_LANG_CROSS_CHAN_ELEM:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s is not supported as a channel element: %s", tn(shown), why);
        break;
    case VELO_LANG_CROSS_SPAWN_ARG:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a spawned task cannot take %s as an argument: %s", tn(shown),
                why);
        break;
    default:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s cannot be deep-copied: %s",
                tn(shown), why);
        break;
    }
}

/* Find @p name in @p sdecl's fields; returns its index or -1. */
int
field_index(const velo_ast_node_t *sdecl, const char *name, uint32_t len)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (f->text_len == len && memcmp(f->text, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}
