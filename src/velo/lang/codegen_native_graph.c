/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_native_graph.c
 * @brief C backend: the struct-graph classification the copy emitters read.
 *
 * The struct-reference edges (field_ref_struct, field_cgproto_type), the
 * graph-node and ref-target tests, the container-of-struct channel and
 * signature scans, the lambda-capture scans, the per-instantiation copy sets
 * (struct_copy_insts, struct_copy_emitted_insts) and
 * program_has_struct_graph_copy. Boundary-copy admissibility itself is
 * codegen_native_boundary.c; the seam is codegen_copy_internal.h.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h" /* velo_lang_capture_set_t */
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/type.h"

#include "typecheck_internal.h" /* struct_satisfies_protocol: the checker's rule */

/* The struct a field @p f references — directly (a struct field), as a List
 * ELEMENT (List[struct]), or as a Dict VALUE (Dict[*, struct]) — or NULL if the
 * field reaches no struct. A struct-reference edge in the struct graph. (For a
 * List/Dict, `->elem` is the element / value type.) Resolved with inst == NULL:
 * only NON-generic structs are boundary-copyable (struct_decl_boundary_copyable
 * rejects a generic), so a type-parameter field never reaches here; revisit
 * this (thread inst) if a generic struct's container field is ever admitted. */
const velo_ast_node_t *
field_ref_struct(const cg_t *cg, const velo_ast_node_t *sdecl,
                 const velo_ast_node_t *f)
{
    cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
    if (ft == CT_STRUCT) {
        const velo_ast_node_t *fsd = field_struct(cg, sdecl, NULL, f);
        /* An @extern handle is a bare C pointer SHARED by value: no copy fn,
         * so no struct-graph edge. */
        return fsd != NULL && struct_is_extern_handle(fsd) ? NULL : fsd;
    }
    if (ft == CT_LIST_I64 || ft == CT_SET_STRUCT || ft == CT_DICT_SI ||
        ft == CT_DICT_II) {
        /* resolved: a generic's `v: T` is a List only under its bind */
        const struct velo_lang_type *ftype =
            tsubst_resolve(field_type(sdecl, NULL, f));
        if (ftype != NULL && ctype_of_type(ftype->elem) == CT_STRUCT) {
            const velo_ast_node_t *esd = nominal_decl(ftype->elem);
            return esd != NULL && struct_is_extern_handle(esd) ? NULL : esd;
        }
    }
    /* CT_SET_STRUCT is present since a Set[Struct] FIELD is legal
     * (the checker accepts it), and leaving it out here made the field-copy
     * loop assign the set pointer plainly -- one set SHARED across a spawn /
     * await / channel crossing, where the VM copies it. */
    return NULL;
}

/* The sum/protocol TYPE field @p f of struct @p sdecl carries — bare, or as a
 * List ELEMENT — or NULL if it carries neither. A cgproto out-edge in the
 * struct-reference graph (JL-S3): read by BOTH struct_has_struct_
 * field (a struct with such a field is an out-edge holder, needing the
 * map-threaded copy JL-S3 threads across this edge exactly as it does a
 * struct edge) and struct_is_ref_target (every VARIANT of a sum, or every
 * SATISFIER of a protocol, found through such a field is a ref TARGET —
 * cgproto_type_admits_struct decides which). Resolved with inst == NULL,
 * mirroring field_ref_struct's own spelling — but unlike that function's
 * comment, NULL here is not "a generic never needs this": a GENERIC struct
 * WITH an active instantiation (Box[Point], reached via struct_is_graph_
 * node_inst / struct_is_ref_target's generic branch) is boundary-copyable
 * and DOES get a graph-node classification through a cgproto field, exactly
 * as a concrete struct does — verified (`Box[T]: x: T` bound to a sum emits
 * a threaded `velo_cguser_Box___I___copy___I___rec`). What makes inst == NULL
 * safe is the AMBIENT `g_tsubst` binding those two callers install before
 * reaching here (tsubst_bind, via struct_inst_subst): field_ctype/field_type/
 * ctype_of_type/sum_decl_of_type all resolve a bare type-parameter field
 * through that ambient binding regardless of the `inst` argument passed
 * explicitly, the same mechanism field_ref_struct's own NULL relies on.
 *
 * ONLY the List ELEMENT arm is checked here (CT_LIST_I64), unlike container_
 * elem_is_cgproto's Dict[SI/II/STRUCT] value arms too — inert today because
 * a Dict[K, <sum/protocol>] value stays declined at the boundary (no dup
 * helper exists), so no emitter arm would ever read a graph-node
 * classification produced through a dict here. Revisit together with
 * container_elem_is_cgproto if a Dict[K,<sum>] crossing is ever admitted —
 * a threaded emitter arm with no matching graph-node classification is
 * exactly the two-inline-copies-on-different-axes shape a named predicate
 * exists to prevent. */
static const struct velo_lang_type *
field_cgproto_type(const cg_t *cg, const velo_ast_node_t *sdecl,
                   const velo_ast_node_t *f)
{
    cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
    if (ft == CT_SUM || ft == CT_PROTOCOL) {
        return field_type(sdecl, NULL, f);
    }
    if (ft == CT_LIST_I64) {
        const struct velo_lang_type *ftype =
            tsubst_resolve(field_type(sdecl, NULL, f));
        if (ftype != NULL) {
            cg_ctype_t et = ctype_of_type(ftype->elem);
            if (et == CT_SUM || et == CT_PROTOCOL) {
                return ftype->elem;
            }
        }
    }
    return NULL;
}

/* True if @p sdecl has a struct-reference edge (a struct, List[struct], or
 * Dict[*,struct] field), OR a cgproto edge (a bare sum/protocol field, or a
 * List[<sum/protocol>] field, JL-S3 — field_cgproto_type) — an out-edge in
 * the struct-reference graph. */
static bool
struct_has_struct_field(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (field_ref_struct(cg, sdecl, f) != NULL ||
            field_cgproto_type(cg, sdecl, f) != NULL) {
            return true;
        }
    }
    return false;
}

/* True if @p sdecl is referenced by some struct's field (a struct field, a
 * List[struct] element, or a Dict[*,struct] value), OR admitted by a
 * sum/protocol some struct carries bare or as a List element (a VARIANT of
 * that sum, or a SATISFIER of that protocol — cgproto_type_admits_struct,
 * JL-S3) — an in-edge in the struct-reference graph. */
static bool
struct_is_ref_target(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *t = cg->prog->items.items[i];
        if (t->kind != VELO_AST_STRUCT_DECL || decl_is_extern(t)) {
            continue;
        }
        /* A field's referenced struct is read from the field's type, which for
         * a GENERIC referrer resolves only under its instantiation: `Box[T].x:
         * T` references Point only at the Box[Point] instantiation. Bind each
         * of the referrer's instantiations (field_ref_struct is g_tsubst-aware)
         * so a concrete struct used only as a generic's type argument is
         * correctly seen as a ref target (a graph node needing a __rec worker).
         */
        if (struct_decl_is_generic(t)) {
            const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
            int count = struct_copy_insts(cg, t, insts);
            for (int k = 0; k < count; k++) {
                struct tsubst_entry sub[2];
                int nsub = struct_inst_subst(t, insts[k], sub);
                tsubst_saved_t save = tsubst_bind(sub, nsub);
                bool hit = false;
                for (size_t j = 0; j < t->items.count && !hit; j++) {
                    const velo_ast_node_t *f = t->items.items[j];
                    hit = field_ref_struct(cg, t, f) == sdecl ||
                          cgproto_type_admits_struct(
                              cg, field_cgproto_type(cg, t, f), sdecl) ||
                          cg_copy_minted_field_reaches_struct(
                              cg, field_type(t, NULL, f), sdecl, CT_OTHER);
                }
                tsubst_restore(save);
                if (hit) {
                    return true;
                }
            }
            continue;
        }
        for (size_t j = 0; j < t->items.count; j++) {
            const velo_ast_node_t *f = t->items.items[j];
            if (field_ref_struct(cg, t, f) == sdecl ||
                cgproto_type_admits_struct(cg, field_cgproto_type(cg, t, f),
                                           sdecl) ||
                cg_copy_minted_field_reaches_struct(cg, field_type(t, NULL, f),
                                                    sdecl, CT_OTHER)) {
                return true;
            }
        }
    }
    return false;
}

/* True if type @p t is a List/Dict whose element / value is struct @p es. */
static bool
type_is_container_of_struct(const struct velo_lang_type *t,
                            const velo_ast_node_t *es)
{
    if (t == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(t);
    if (ct != CT_LIST_I64 && ct != CT_SET_STRUCT && ct != CT_DICT_SI &&
        ct != CT_DICT_II) {
        return false;
    }
    return nominal_decl(t->elem) == es;
}

typedef struct {
    const velo_ast_node_t *es;
    cg_ctype_t ft;
} node_has_chan_of_container_of_struct_q_t;

static velo_ast_visit_t
node_has_chan_of_container_of_struct_visit(const velo_ast_node_t *node,
                                           void *ctx)
{
    const velo_ast_node_t *es =
        ((node_has_chan_of_container_of_struct_q_t *)ctx)->es;
    cg_ctype_t ft = ((node_has_chan_of_container_of_struct_q_t *)ctx)->ft;
    if (node->rtype != NULL && ctype_of(node) == CT_CHAN) {
        /* The element AND, for a request channel `Chan[Req, Resp]`, the
         * reply type (`key`): a `reply` copies its value through the same
         * helper a send does (a `Chan[int, List[P]]`
         * reply named a never-emitted copylist helper). */
        const struct velo_lang_type *rt = tsubst_resolve(node->rtype);
        const struct velo_lang_type *pays[2] = {
            container_elem_type_of(node->rtype), rt != NULL ? rt->key : NULL};
        for (int k = 0; k < 2; k++) {
            const struct velo_lang_type *et = tsubst_resolve(pays[k]);
            bool hit = ft == CT_OTHER
                           ? type_is_container_of_struct(et, es)
                           : (et != NULL && ctype_of_type(et) == ft &&
                              nominal_decl(et->elem) == es);
            if (hit) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* True if @p node's subtree names a `Chan[C]` whose element C is a container of
 * struct @p es — of container ctype @p ft, or of ANY container ctype when @p ft
 * is CT_OTHER.
 *
 * A channel carries its element across a task boundary exactly as a parameter
 * or a result does, so `Chan[List[S]]` needs S's __rec worker and S's
 * container-copy helper for the same reason a bare `List[S]` parameter does.
 * Walks the BODY rather than the signature because a channel can be entirely
 * task-local (minted, sent on, and received in one task), in which case its
 * type appears in no signature at all. */
static bool
node_has_chan_of_container_of_struct(const velo_ast_node_t *node,
                                     const velo_ast_node_t *es, cg_ctype_t ft)
{
    node_has_chan_of_container_of_struct_q_t q = {es, ft};
    return velo_ast_visit(node, node_has_chan_of_container_of_struct_visit, &q);
}

/* program_has_chan_of_container_of_struct's decl_has_feature_ctx trampoline
 * and bundled context: @p es and @p ft are fixed for one program-wide scan,
 * so both ride together in @p ctx. */
struct chan_container_scan_ctx {
    const velo_ast_node_t *es;
    cg_ctype_t ft;
};

static bool
node_has_chan_of_container_of_struct_ctx(const velo_ast_node_t *node,
                                         const void *ctx)
{
    const struct chan_container_scan_ctx *c = ctx;
    return node_has_chan_of_container_of_struct(node, c->es, c->ft);
}

/* Run node_has_chan_of_container_of_struct over EVERY executable body in the
 * program — each task's, and each struct METHOD's. A method may take a
 * `Chan[C]` parameter and send on it just as a task can, so a scan that visits
 * only task bodies emits a call to a never-defined copy helper (program_any_fn
 * states the same rule for the body-feature detectors that can use it: a method
 * body is scanned exactly like a task body; these two take extra arguments, so
 * they share this walk instead).
 *
 * Routed through decl_has_feature_ctx (one call per top-level decl covers a
 * TASK_DECL's own param defaults and a STRUCT/ENUM's own field defaults, beside
 * the task/method bodies). AUDITED for decl-level defaults and found NOT
 * reproducible: unlike decl_has_channels/program_uses_struct_set_of, the __rec
 * copy worker this latch gates is only ever REFERENCED at an actual send/recv
 * of the container-of-struct element -- a BODY operation on a channel that must
 * already be bound, same as decl_has_byref_chan (codegen_feature.c). A `ch:
 * Chan[List [S]] = Chan()` default with `ch` never touched in the body
 * constructs a channel and references no copy code at all, so there is no
 * default-only shape this latch could miss -- the scan of defaults is a proven
 * no-op today, routed through the walker anyway. */
bool
program_has_chan_of_container_of_struct_walk(const cg_t *cg,
                                             const velo_ast_node_t *es,
                                             cg_ctype_t ft)
{
    struct chan_container_scan_ctx ctx = {es, ft};
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if ((d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            decl_has_feature_ctx(d, node_has_chan_of_container_of_struct_ctx,
                                 &ctx)) {
            return true;
        }
    }
    return false;
}

/* One payload type of a channel the program names: its element struct and
 * container ctype, as the walk's `hit` test reads them. */
struct cg_chan_container_hit {
    const velo_ast_node_t *es;
    cg_ctype_t ct;
    struct cg_chan_container_hit *next;
};

struct chan_hit_collect {
    cg_t *cg;
    bool oom;
};

static velo_ast_visit_t
chan_hit_collect_visit(const velo_ast_node_t *node, void *ctx)
{
    struct chan_hit_collect *c = ctx;
    if (node->rtype == NULL || ctype_of(node) != CT_CHAN) {
        return VELO_AST_VISIT_DESCEND;
    }
    const struct velo_lang_type *rt = tsubst_resolve(node->rtype);
    const struct velo_lang_type *pays[2] = {container_elem_type_of(node->rtype),
                                            rt != NULL ? rt->key : NULL};
    for (int k = 0; k < 2; k++) {
        const struct velo_lang_type *et = tsubst_resolve(pays[k]);
        if (et == NULL) {
            continue;
        }
        const velo_ast_node_t *es = nominal_decl(et->elem);
        if (es == NULL) {
            continue;
        }
        cg_ctype_t ct = ctype_of_type(et);
        bool seen = false;
        for (const struct cg_chan_container_hit *o = c->cg->memo_chan_hits;
             o != NULL; o = o->next) {
            seen = seen || (o->es == es && o->ct == ct);
        }
        if (seen) {
            continue;
        }
        struct cg_chan_container_hit *h =
            velo_arena_alloc(&c->cg->cx_arena, sizeof *h);
        if (h == NULL) {
            c->oom = true;
            return VELO_AST_VISIT_STOP;
        }
        h->es = es;
        h->ct = ct;
        h->next = c->cg->memo_chan_hits;
        c->cg->memo_chan_hits = h;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
chan_hit_collect_node(const velo_ast_node_t *node, const void *ctx)
{
    (void)velo_ast_visit(node, chan_hit_collect_visit, (void *)ctx);
    return ((const struct chan_hit_collect *)ctx)->oom;
}

/* ONE walk of every body collects the distinct (struct, container ctype)
 * channel payloads; the answer for any (es, ft) is then a scan of that short
 * list. struct_needs_container_copy asks once per struct, and a walk per ask
 * would be O(structs x program). Same tests as
 * program_has_chan_of_container_of_struct_walk, the oracle. @p es is non-NULL.
 * The memo holds the UNBOUND answer: asked under a generic substitution (a
 * generic struct's instance, struct_is_graph_node_inst), the walk answers
 * instead, so a binding is never baked into the memo nor read out of it. A
 * payload still holding a type variable is not collected; the unit test pins
 * the memo against the walk, unbound and under an instance's binding. */
bool
program_has_chan_of_container_of_struct(const cg_t *cg,
                                        const velo_ast_node_t *es,
                                        cg_ctype_t ft)
{
    cg_t *m = (cg_t *)cg; /* the memo is logically const */
    assert(es != NULL);
    if (tsubst_bound()) {
        return program_has_chan_of_container_of_struct_walk(cg, es, ft);
    }
    if (!m->memo_chan_hits_done) {
        struct chan_hit_collect c = {m, false};
        tsubst_assert_unbound();
        for (size_t i = 0; i < cg->prog->items.count && !c.oom; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (d->kind == VELO_AST_TASK_DECL ||
                d->kind == VELO_AST_STRUCT_DECL ||
                d->kind == VELO_AST_ENUM_DECL) {
                (void)decl_has_feature_ctx(d, chan_hit_collect_node, &c);
            }
        }
        if (c.oom) {
            m->memo_chan_hits = NULL;
            return program_has_chan_of_container_of_struct_walk(cg, es, ft);
        }
        m->memo_chan_hits_done = true;
    }
    for (const struct cg_chan_container_hit *h = m->memo_chan_hits; h != NULL;
         h = h->next) {
        if (h->es != es) {
            continue;
        }
        if (ft == CT_OTHER ? (h->ct == CT_LIST_I64 || h->ct == CT_SET_STRUCT ||
                              h->ct == CT_DICT_SI || h->ct == CT_DICT_II)
                           : h->ct == ft) {
            return true;
        }
    }
    return false;
}

/* Does @p d — a task or a METHOD — take or return a container whose element /
 * value is struct @p es (of container ctype @p ft, or any container ctype
 * when @p ft is CT_OTHER)? */
static bool
decl_sig_has_container_of_struct(const velo_ast_node_t *d,
                                 const velo_ast_node_t *es, cg_ctype_t ft)
{
    for (size_t j = 0; j < d->items.count; j++) {
        const struct velo_lang_type *pt = d->items.items[j]->rtype;
        if (type_is_container_of_struct(pt, es) &&
            (ft == CT_OTHER || ctype_of_type(pt) == ft)) {
            return true;
        }
    }
    const struct velo_lang_type *rt = tsubst_resolve(task_ret_type(d));
    /* A fallible result's ok half crosses as the result does
     * (lower_child_future_fulfill's container ok-half arm). */
    if (rt != NULL && rt->kind == VELO_LT_ERRUNION) {
        rt = tsubst_resolve(rt->elem);
    }
    return type_is_container_of_struct(rt, es) &&
           (ft == CT_OTHER || ctype_of_type(rt) == ft);
}

/* @ref program_sig_has_container_of_struct (codegen_copy_internal.h). Walks
 * every task AND every struct/enum METHOD signature. Methods are included: a
 * parking method taking a `List[<struct>]` argument deep-copies it at its
 * sync-call-to-async hidden spawn exactly as a task does; a walk of task
 * signatures only would name a `velo_cguser_copylist_<S>__rec` nobody emits. */
bool
program_sig_has_container_of_struct(const cg_t *cg, const velo_ast_node_t *es,
                                    cg_ctype_t ft)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            if (decl_sig_has_container_of_struct(d, es, ft)) {
                return true;
            }
            continue;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (md->kind == VELO_AST_TASK_DECL &&
                    decl_sig_has_container_of_struct(md, es, ft)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* True if @p sdecl is a List/Dict ELEMENT of something that crosses a task
 * boundary: a task's parameter or return type, or a channel's element type (a
 * bare List[S]/Dict[*,S] going across), or an inner level of a minted copy
 * (`List[List[S]]`), or of a container a `.deepcopy()` copies -- the field
 * case is already covered by struct_is_ref_target (via field_ref_struct).
 * Such a struct needs the map-threaded __rec worker even if no struct FIELD
 * references it. */
static bool
struct_is_boundary_container_elem(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    return program_has_chan_of_container_of_struct(cg, sdecl, CT_OTHER) ||
           program_sig_has_container_of_struct(cg, sdecl, CT_OTHER) ||
           program_copy_minted_reaches_struct(cg, sdecl, CT_OTHER) ||
           program_deepcopies_container_of(cg, sdecl, CT_OTHER);
}

/* True if @p sdecl is named as a VARIANT of some sum, or STRUCTURALLY
 * SATISFIES some protocol, declared ANYWHERE in the program — regardless of
 * whether any struct FIELD carries that sum/protocol type (struct_is_ref_
 * target's cgproto disjunct only sees a sum/protocol reached through a
 * struct field). A cgproto value of that sum/protocol type can hold
 * @p sdecl as its obj at ANY crossing of that type, including a BARE
 * List[<sum/protocol>] or Chan[...] spawn arg/return with no enclosing
 * struct at all — the shape struct_is_ref_target's field-based disjunct
 * misses entirely (JL-S3 review finding, without this, the SAME
 * flat variant shared twice in exactly that bare-crossing shape still lost
 * identity — the very p4c divergence DEC-JL-3 exists to close, just outside
 * the one test shape (a struct field) the field-based disjunct covers).
 * Over-inclusive by construction — a sum/protocol the program never
 * actually crosses still counts its variants as graph nodes — read through the
 * checker's exact protocol satisfaction: a false graph-node
 * classification costs one extra (empty) map lookup per copy, never a wrong
 * answer. Read only by struct_is_graph_node, so every reader of graph-ness
 * stays in lockstep automatically. */
static bool
struct_is_cgproto_variant(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_SUM_DECL) {
            for (size_t j = 0; j < d->items.count; j++) {
                const velo_ast_node_t *v = d->items.items[j];
                if (find_struct_by_name(cg, v->mod_id, v->text, v->text_len) ==
                    sdecl) {
                    return true;
                }
            }
        } else if (d->kind == VELO_AST_PROTOCOL_DECL) {
            if (struct_satisfies_protocol(sdecl, d)) {
                return true;
            }
        }
    }
    return false;
}

/* The two graph-node disjuncts (defined below
 * struct_is_graph_node, each with its own doc). */
static bool struct_has_fn_field(const cg_t *cg, const velo_ast_node_t *sdecl);
static bool struct_has_container_field(const cg_t *cg,
                                       const velo_ast_node_t *sdecl);
static bool program_lambda_captures_struct(const cg_t *cg,
                                           const velo_ast_node_t *sdecl);

/* True if @p sdecl participates in a struct-reference graph — it references a
 * struct (a struct, List[struct], or Dict[*,struct] field), it IS referenced
 * by one, it is a List/Dict/Chan element crossing a task boundary or the
 * element of a deep-copied container, or it is a sum VARIANT / protocol
 * SATISFIER anywhere in the program (struct_is_ cgproto_variant — the
 * bare/no-enclosing-struct crossing shape). Such a struct crosses a boundary
 * via the cycle/sharing-safe MAP-THREADED copy (a wrapper that seeds a
 * src->copy map + a __rec worker); an isolated struct keeps the simpler flat
 * copy. Every struct reachable from a graph node is itself a ref-target, so it
 * is also a graph node — hence the recursion always targets a __rec worker and
 * no sharing is lost. */
bool
struct_is_graph_node(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    return struct_has_struct_field(cg, sdecl) ||
           struct_is_ref_target(cg, sdecl) ||
           struct_is_boundary_container_elem(cg, sdecl) ||
           struct_is_cgproto_variant(cg, sdecl) ||
           struct_has_fn_field(cg, sdecl) ||
           struct_has_container_field(cg, sdecl) ||
           program_lambda_captures_struct(cg, sdecl);
}

/* True if @p sdecl has a List / Set / Dict field of scalars or strs ), or an
 * Array field. Such a container is a by-reference heap object the VM's cow_map
 * copies ONCE however many names reach it (`S(a=xs, b=xs)`, or two structs
 * holding `xs`), so the struct's copy must be the map-threaded __rec worker and
 * the field's dup wrapped in the shared seen-map (velo_cgseen_get / _put; an
 * Array through velo_cgarray_copy__rec); a flat copy would hand the child two
 * lists where the VM has one. Over-inclusive like struct_is_cgproto_variant: a
 * struct whose containers are never shared still pays one map lookup per copy,
 * never a wrong answer. A container of structs is already a graph edge
 * (struct_has_struct_field). A tuple holding anything by reference threads the
 * same map through its `___I___copy___I___rec`. */
static bool
struct_has_container_field(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        cg_ctype_t ft = field_ctype(cg, sdecl, NULL, sdecl->items.items[i]);
        if (container_c_type(ft) != NULL || ft == CT_ARRAY) {
            return true;
        }
        if (ft == CT_TUPLE && !cg_copy_tuple_is_leaf(field_type(
                                  sdecl, NULL, sdecl->items.items[i]))) {
            return true;
        }
    }
    return false;
}

/* True if @p sdecl has a FUNCTION-VALUE field. A function
 * value is a record of its captures, which may reach any struct -- this one
 * included (`n.f = lambda: n.k`) -- so the struct's copy must be the
 * map-threaded __rec worker for the cycle to terminate and a shared node to
 * copy once; the field copies through velo_cgclosure_copy_<m>___I___rec with
 * the same `velo__seen`. g_tsubst-aware like field_ref_struct. */
static bool
struct_has_fn_field(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        if (field_ctype(cg, sdecl, NULL, sdecl->items.items[i]) == CT_FUNC) {
            return true;
        }
    }
    return false;
}

/* @ref program_any_lambda_capture (codegen_copy_internal.h). */
bool
program_any_lambda_capture(const cg_t *cg,
                           bool (*pred)(const cg_t *,
                                        const struct velo_lang_type *,
                                        const void *),
                           const void *ctx)
{
    for (int li = 0; li < cg->nlambdas; li++) {
        const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, cg->lambdas[li]);
        if (cs == NULL) {
            continue;
        }
        for (uint32_t c = 0; c < cs->count; c++) {
            if (pred(cg, tsubst_resolve(cs->caps[c].type), ctx)) {
                return true;
            }
        }
    }
    return false;
}

static bool
capture_is_struct(const cg_t *cg, const struct velo_lang_type *t,
                  const void *ctx)
{
    (void)cg;
    if (t == NULL) {
        return false;
    }
    /* A tuple position (nested tuples included): the tuple's
     * `___I___copy___I___rec` threads the seen-map through a struct position
     * only when that struct is a graph node, so a struct reaching the closure
     * ONLY through tuples must make it one. */
    if (ctype_of_type(t) == CT_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (capture_is_struct(cg, tsubst_resolve(t->elems[i]), ctx)) {
                return true;
            }
        }
    }
    /* The struct itself, or a List / Set / Dict of it (the container copy
     * helper struct_needs_container_copy emits for the capture threads the
     * element struct's __rec, which only a graph node has). */
    return (ctype_of_type(t) == CT_STRUCT &&
            nominal_decl(t) == (const velo_ast_node_t *)ctx) ||
           container_elem_struct_of(t) == (const velo_ast_node_t *)ctx;
}

/* True if some registered lambda CAPTURES a value of struct @p sdecl: a
 * crossing closure copies its captures, so a captured struct is a ref target of
 * the record exactly as it would be of a struct field -- two closures capturing
 * one struct must copy it ONCE (the VM's cow_map shares it; a method called
 * through either closure would otherwise write one of two natives copies).
 * Over-inclusive like struct_is_cgproto_variant: a lambda that never crosses
 * still makes its capture a graph node, at the cost of one empty map lookup per
 * copy, never a wrong answer. */
static bool
program_lambda_captures_struct(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    return program_any_lambda_capture(cg, capture_is_struct, sdecl);
}

/* True if struct @p sdecl is a GRAPH node under instantiation @p inst — its
 * graph-ness (a struct / container-of-struct field, or being a ref target) is
 * read from the field types, which for a generic resolve only under the
 * instantiation's substitution. A generic flat under one instantiation
 * (Box[int]) but a graph under another (Box[Point]) is judged per inst; the
 * copy EMITTER (emit_native_struct_copy_one) binds the same g_tsubst, so this
 * and the emitter agree. */
bool
struct_is_graph_node_inst(const cg_t *cg, const velo_ast_node_t *sdecl,
                          const struct velo_lang_type *inst)
{
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    bool g = struct_is_graph_node(cg, sdecl);
    tsubst_restore(save);
    return g;
}

/* The instantiations for which struct @p d emits a copy (a generic: one per
 * distinct instantiation; a non-generic: one, NULL). Returns the count into
 * @p insts (which must hold VELO_CG_MAX_INSTS). */
int
struct_copy_insts(const cg_t *cg, const velo_ast_node_t *d,
                  const struct velo_lang_type *insts[VELO_CG_MAX_INSTS])
{
    if (!struct_decl_is_generic(d)) {
        insts[0] = NULL;
        return 1;
    }
    if (struct_is_multi(cg, d)) {
        return collect_struct_insts(cg, d, insts);
    }
    insts[0] = struct_single_inst(cg, d);
    return 1;
}

/* @ref struct_copy_emitted_insts (codegen_copy_internal.h). */
int
struct_copy_emitted_insts(const cg_t *cg, const velo_ast_node_t *d,
                          const struct velo_lang_type *insts[VELO_CG_MAX_INSTS])
{
    if (d->kind != VELO_AST_STRUCT_DECL || decl_is_extern(d)) {
        return 0;
    }
    if (struct_decl_boundary_copyable(cg, d) ||
        struct_decl_refusal_capable(cg, d)) {
        return struct_copy_insts(cg, d, insts);
    }
    if (!struct_decl_is_generic(d) || !struct_is_multi(cg, d)) {
        return 0;
    }
    /* A multi generic some of whose instantiations copy: an enclosing struct
     * asks for its field's instantiation alone (Outer.i: Only[int] beside an
     * uncopyable Only[Only[int]]), so that instantiation's copy is emitted. */
    const struct velo_lang_type *all[VELO_CG_MAX_INSTS];
    int count = collect_struct_insts(cg, d, all);
    int n = 0;
    for (int k = 0; k < count; k++) {
        const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
        if (struct_decl_boundary_copyable_rec(cg, d, all[k], path, 0)) {
            insts[n++] = all[k];
        }
    }
    return n;
}

/* True if the program emits any GRAPH-node struct copy — such a copy uses the
 * velo_cgdict_ii src->copy map, so the generated C must #include cgobj.h even
 * if the program otherwise uses no string/list/set/dict. A GENERIC struct is
 * judged per instantiation (struct_is_graph_node_inst), matching the copy
 * emitter: Box[Point] is a graph node though the inst-free Box (x: T) is not.
 */
bool
program_has_struct_graph_copy(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
        int count = struct_copy_emitted_insts(cg, d, insts);
        for (int k = 0; k < count; k++) {
            if (struct_is_graph_node_inst(cg, d, insts[k])) {
                return true;
            }
        }
    }
    return false;
}

/* @ref type_crosses_by_aligned_copy (codegen_copy_internal.h). */
bool
type_crosses_by_aligned_copy(const struct velo_lang_type *t)
{
    return ctype_of_type(t) == CT_ARRAY;
}
