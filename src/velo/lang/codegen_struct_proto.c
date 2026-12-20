/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_struct_proto.c
 * @brief C backend, struct declarations: sum and protocol-list copies.
 *
 * Which programs need the sum / protocol boundary copy, and the sum copy,
 * shallow protocol copy and protocol-list duplicate helpers.
 */

#include <stdbool.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */

#include "typecheck_internal.h" /* struct_satisfies_protocol */

/* True if @p node's subtree SENDS a sum/protocol value, OR a LIST of one
 * (LG-S6/DEC-LG-8), on a channel: both deep-copy with velo_cgproto_copy — the
 * bare value directly, a List element via velo_cglist_proto_dup, which calls
 * it per element — exactly as a spawn boundary does. */
static velo_ast_visit_t
node_sends_cgproto_chan_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node_is_chan_byref_send(node)) {
        /* The PAYLOAD's type — a send's/ask's request element, a reply's
         * reply type — not blindly the channel's elem. */
        const struct velo_lang_type *pt = chan_op_payload_type(node);
        bool proto = false;
        (void)boundary_value_is_byref(ctype_of_type(pt), &proto);
        if (proto || container_elem_is_cgproto(pt)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_sends_cgproto_chan(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_sends_cgproto_chan_visit, NULL);
}

/* Does @p task's OWN boundary (its params, or its result) need
 * velo_cgproto_copy — a cgproto PARAM (privatised at spawn), a cgproto
 * RESULT (deep-copied into a region the child owns at the fulfill), a
 * LIST-of-cgproto param/return (LG-S6/velo_cglist_proto_dup calls
 * velo_cgproto_copy per element), or a FALLIBLE (CT_ERRUNION) result (whose
 * error half always crosses through the same helper)?
 *
 * @p task is a CHILD-SHAPED, REACHABLE declaration — a top-level task OR a
 * struct/enum METHOD, the spawn graph making no distinction between the two
 * (cg_spawn_graph_build's doc: "method bodies contribute... IMPLICIT
 * edges to the child-shape answer", exactly the edge a sync-call-to-async
 * method callee records). The caller checks reachability and child-shape;
 * this asks only about the SHAPE of the crossing.
 *
 * ONE COPY read by BOTH of program_needs_proto_copy's loops — a top-level
 * task and a struct/enum method — so the two cannot drift about which
 * crossing shapes need the definition. Asking only about a CHANNEL send
 * (node_sends_cgproto_chan) and never about the method's own param/result
 * boundary would leave a fallible PARKING METHOD's error half referencing an
 * un-emitted velo_cgproto_copy (an implicit declaration). */
static bool
task_boundary_needs_proto_copy(const cg_t *cg, const velo_ast_node_t *task)
{
    if (task_ret_cgproto_crosses_boundary_ok(cg, task) ||
        task_ret_refused_at_await(cg, task)) {
        return true;
    }
    if (container_elem_is_cgproto(task_ret_type(task))) {
        return true;
    }
    if (task_ret_ctype(cg, task) == CT_ERRUNION) {
        return true;
    }
    for (size_t p = 0; p < task->items.count; p++) {
        cg_ctype_t pt = param_ctype(cg, task->items.items[p]);
        if (pt == CT_SUM || pt == CT_PROTOCOL) {
            return true;
        }
        if (container_elem_is_cgproto(task->items.items[p]->rtype)) {
            return true;
        }
    }
    return false;
}

/* program_any_lambda_capture's predicate for program_needs_proto_copy: a
 * capture that is a sum / protocol, or a List of one. */
static bool
capture_reaches_cgproto(const cg_t *cg, const struct velo_lang_type *t,
                        const void *ctx)
{
    (void)cg;
    (void)ctx;
    return t != NULL &&
           (ct_is_cgproto(ctype_of_type(t)) || container_elem_is_cgproto(t));
}

/* An `x.deepcopy()` receiver that reaches velo_cgproto_copy directly: a bare
 * sum / protocol (ARG_COPY_CGPROTO) or a List of one (velo_cglist_proto_dup,
 * emitted beside it). A struct / container-of-struct receiver reaches it only
 * through a cgproto FIELD, which program_needs_proto_copy's struct scan
 * already answers. */
static bool
deepcopy_reaches_cgproto(const cg_t *cg, const struct velo_lang_type *t,
                         const void *ctx)
{
    (void)cg;
    (void)ctx;
    return t != NULL &&
           (ct_is_cgproto(ctype_of_type(t)) || container_elem_is_cgproto(t));
}

typedef struct {
    const cg_t *cg;
} tuple_cgproto_q_t;

static velo_ast_visit_t
tuple_cgproto_visit(const velo_ast_node_t *n, void *ctx)
{
    const tuple_cgproto_q_t *q = (const tuple_cgproto_q_t *)ctx;
    return cg_copy_tuple_reaches_cgproto(q->cg, n->rtype)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

/* Does any node of the program carry a tuple cg_copy_tuple_reaches_cgproto
 * answers yes for? */
static bool
program_tuple_reaches_cgproto(const cg_t *cg)
{
    tuple_cgproto_q_t q = {cg};
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (velo_ast_visit(cg->prog->items.items[i], tuple_cgproto_visit, &q)) {
            return true;
        }
    }
    return false;
}

/* True if the program crosses a task boundary with a SUM (CT_SUM) or PROTOCOL
 * (CT_PROTOCOL) value, BARE or riding a List (LG-S6/DEC-LG-8) — a spawn
 * parameter/return, or a channel element. Then the spawn-privatise / fulfill /
 * channel send references velo_cgproto_copy directly (a bare value) or
 * indirectly (velo_cglist_proto_dup calls it per element), so its definition
 * is emitted either way — gates BOTH emit_native_sum_copy and
 * emit_native_proto_list_dup, since a program with only a List[<sum>]
 * crossing and no bare one needs velo_cgproto_copy just the same. (A cgproto
 * value used only in a task BODY needs no copy; the deep-copy is a boundary
 * concern.)
 *
 * The two node_sends_cgproto_chan scans below go through
 * decl_has_feature (so a task's or method's own parameter defaults are
 * scanned too, not only its body). A
 * `send` is an OPERATION on an already-live channel -- the same "needs a
 * live binding a default cannot supply" reasoning as decl_has_byref_chan and
 * program_has_chan_of_container_of_struct above -- so the widened scan is a
 * no-op for a default-only shape today, routed through the walker
 * anyway. */
bool
program_needs_proto_copy(const cg_t *cg)
{
    /* `x.deepcopy()` of a sum / protocol or a List of one. */
    if (program_deepcopies(cg, deepcopy_reaches_cgproto, NULL)) {
        return true;
    }
    /* A lambda CAPTURING a sum / protocol value, or a List of one: its crossing
     * copy (velo_cglambda_<i>_copy, emitted whenever its captures are copyable
     * -- lambda_caps_cross_ok -- and referenced by its layout word, so never
     * dead) calls velo_cgproto_copy__rec / velo_cglist_proto_dup__rec. */
    if (program_any_lambda_capture(cg, capture_reaches_cgproto, NULL)) {
        return true;
    }
    /* A tuple shape with a sum / protocol position: its `_copy`, emitted for
     * every shape whether or not one crosses, names the copy. */
    if ((program_has_sum_decl(cg) || program_has_protocols(cg)) &&
        program_tuple_reaches_cgproto(cg)) {
        return true;
    }
    /* A minted copy (a `.deepcopy()` receiver, a crossing or a capture of a
     * nested container) with a sum / protocol slot. */
    if (program_copy_minted_reaches_cgproto(cg)) {
        return true;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        /* A boundary-copyable struct with a List-of-cgproto FIELD
         * (LG-S6/DEC-LG-8, e.g. `struct Bag { items: List[Shape] }` crossing
         * as a spawn arg/await result), OR a BARE cgproto FIELD (e.g. `struct
         * JEntry { value: Json }`): its OWN generated
         * velo_cguser_<S>___I___copy calls velo_cgproto_copy__rec /
         * velo_cglist_proto_dup__rec regardless of whether the struct itself is
         * ever a bare boundary value — the struct-field copy
         * (emit_native_struct_copy_fields) is emitted for every
         * boundary-copyable struct unconditionally (the loop a few screens
         * below this one), independent of the task-param/return/chan checks
         * further down, so it needs its own scan here. Per instantiation,
         * mirroring the emission loop (struct_copy_emitted_insts): an
         * instantiation with no copy fn is skipped. */
        if (d->kind == VELO_AST_STRUCT_DECL) {
            const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
            int count = struct_copy_emitted_insts(cg, d, insts);
            for (int k = 0; k < count; k++) {
                /* Under the instantiation's bind, as the copy emission runs:
                 * a nested field's `T` resolves only through it. */
                struct tsubst_entry sub[2];
                int nsub = struct_inst_subst(d, insts[k], sub);
                tsubst_saved_t save = tsubst_bind(sub, nsub);
                bool hit = false;
                for (size_t f = 0; f < d->items.count && !hit; f++) {
                    const struct velo_lang_type *ftype =
                        field_type(d, insts[k], d->items.items[f]);
                    hit = container_elem_is_cgproto(ftype) ||
                          ct_is_cgproto(ctype_of_type(ftype)) ||
                          cg_copy_minted_reaches_cgproto(cg, ftype);
                }
                tsubst_restore(save);
                if (hit) {
                    return true;
                }
            }
        }
        /* task_reachable throughout: the code that REFERENCES
         * velo_cgproto_copy is only emitted for a REACHABLE task
         * (emit_native_async_run is skipped for an unreachable one), so a
         * cgproto-param target spawned only by dead code must not emit the
         * definition — an unreferenced `static` trips
         * -Werror=unused-function. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL && !struct_emits_nothing(cg, d)) {
            /* An enum method can send one on a channel exactly
             * as a struct method can. A struct METHOD may send a sum/protocol
             * on a channel too, and its
             * body is emitted whenever the struct is — so it references
             * velo_cgproto_copy exactly as a task body would. This condition is
             * a literal copy of the method-body emission loop's, not an
             * approximation of it, so the two cannot drift apart silently.
             *
             * The direction that HARD-fails is the narrow one: miss a reference
             * and the generated C has an implicit declaration. Over-reaching
             * leaves a dead `static`, which the parity harness does not compile
             * with -Wall, and which the emitter already produces elsewhere
             * (a boundary-copyable struct that never crosses still gets its
             * velo_cguser_<S>___I___copy). Mirror exactly anyway — a dead
             * helper in the C we hand a user is still something to avoid. */
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (decl_has_feature(md, node_sends_cgproto_chan)) {
                    return true;
                }
                /* A struct/enum METHOD is a spawn-graph member in its own
                 * right (cg_spawn_graph_decl_is_method) — a PARKING method
                 * called via the sync-call-to-async ruling is child-shaped
                 * exactly as a top-level task would be, and its boundary
                 * (params, or a fallible/cgproto result) needs the same
                 * check the task branch below runs on itself. Missing this
                 * is a fallible parking method's error half
                 * referenced velo_cgproto_copy with no definition emitted. */
                if (task_reachable(cg, md) && task_is_child_shape(cg, md) &&
                    task_boundary_needs_proto_copy(cg, md)) {
                    return true;
                }
            }
            continue;
        }
        if (d->kind != VELO_AST_TASK_DECL || !task_reachable(cg, d)) {
            continue;
        }
        if (decl_has_feature(d, node_sends_cgproto_chan)) {
            return true;
        }
        if (!task_is_child_shape(cg, d)) {
            continue;
        }
        if (task_boundary_needs_proto_copy(cg, d)) {
            return true;
        }
    }
    return false;
}

/* The protocol of the program struct @p s satisfies when it satisfies exactly
 * one (the refusal text names it), else NULL. */
static const velo_ast_node_t *
refusal_protocol_of(const cg_t *cg, const velo_ast_node_t *s)
{
    const velo_ast_node_t *found = NULL;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *p = cg->prog->items.items[i];
        if (p->kind == VELO_AST_PROTOCOL_DECL &&
            struct_satisfies_protocol(s, p)) {
            if (found != NULL) {
                return NULL;
            }
            found = p;
        }
    }
    return found;
}

/* The head of velo_cgrefuse_<S>: a definition's or a prototype's. */
static void
emit_refuse_head(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *sd)
{
    cx_push(cg, seq, cx_text(cg, "static bool\n"));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, sd->mod_id, sd,
                         "velo_cgrefuse_", NULL, 0, NULL));
    cx_push(cg, seq, cx_text(cg, "(const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, sd->mod_id, sd, NULL, NULL,
                         0, NULL));
    cx_push(cg, seq,
            cx_text(cg, " *velo__s, velo_lang_cross_walk_t *velo__w)"));
}

/* One struct frame's unwind of field @p f of @p sd: the field joins the
 * member path (crossnote.h), the way the VM's deep copy prepends it. */
static void
emit_refuse_unwind(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *sd,
                   const velo_ast_node_t *f)
{
    uint32_t slen = 0;
    const char *sname = velo_ast_struct_note_name(sd, &slen);
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_lang_cross_unwind(velo__w, \"%.*s\", %zu, "
                     "\"%.*s\", %zu, NULL, 0);\n",
                     (int)f->text_len, f->text, (size_t)f->text_len, (int)slen,
                     sname, (size_t)slen));
}

/* The per-value refusal check of a refusal-capable struct @p sd: walks its
 * fields in order, as the VM's deep copy does, and answers true at the first
 * File / Socket it actually holds (or the first nested value that does),
 * leaving the member path in @p velo__w. A field that cannot hold one is not
 * visited; an empty `Inner | None` is a NULL object and is skipped. */
static void
emit_refuse_check(cg_t *cg, const velo_ast_node_t *sd)
{
    cx_node_t *seq = cx_seq(cg);
    emit_refuse_head(cg, seq, sd);
    cx_push(cg, seq,
            cx_text(cg, "\n{\n    if (velo__s == NULL) {\n"
                        "        return false;\n    }\n"));
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        if (f->kind != VELO_AST_FIELD) {
            continue;
        }
        cg_ctype_t ft = field_ctype(cg, sd, NULL, f);
        const velo_ast_node_t *fs =
            ft == CT_STRUCT ? field_struct(cg, sd, NULL, f) : NULL;
        if (ft == CT_FILE || ft == CT_SOCKET) {
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo_lang_cross_leaf(velo__w, \"%s\");\n"
                             "    ",
                             ft == CT_FILE ? "File" : "Socket"));
            emit_refuse_unwind(cg, seq, sd, f);
            cx_push(cg, seq, cx_text(cg, "    return true;\n}\n\n"));
            cx_write(cg, seq);
            return; /* nothing after an unconditional refusal is reachable */
        }
        if (ft == CT_CHAN || ft == CT_SHARED) {
            /* A channel element refuses these behind a protocol; a spawn
             * argument shares them (the window says which). */
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    if (velo_cgcross_conduits()) {\n"
                             "        velo_lang_cross_leaf(velo__w, \"%s\");\n"
                             "        ",
                             ft == CT_CHAN ? "Chan" : "shared collection"));
            emit_refuse_unwind(cg, seq, sd, f);
            cx_push(cg, seq, cx_text(cg, "        return true;\n    }\n"));
        } else if (fs != NULL && struct_decl_refusal_capable(cg, fs)) {
            cx_push(cg, seq, cx_text(cg, "    if ("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_user_name_pfx, fs->mod_id, fs,
                                 "velo_cgrefuse_", NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, "(velo__s->"));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq, cx_text(cg, ", velo__w)) {\n        "));
            emit_refuse_unwind(cg, seq, sd, f);
            cx_push(cg, seq, cx_text(cg, "        return true;\n    }\n"));
        } else if (ft == CT_PROTOCOL) {
            cx_push(cg, seq,
                    cx_text(cg, "    if (velo_cgrefuse_proto("
                                "velo__s->"));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq, cx_text(cg, ", velo__w)) {\n        "));
            emit_refuse_unwind(cg, seq, sd, f);
            cx_push(cg, seq, cx_text(cg, "        return true;\n    }\n"));
        }
    }
    cx_push(cg, seq, cx_text(cg, "    return false;\n}\n\n"));
    cx_write(cg, seq);
}

/* The refusal checks of every refusal-capable struct, and the dispatch
 * `velo_cgrefuse_proto(v, w)` over them by tag: true when the value behind a
 * sum / protocol holds a File / Socket, with the note closed at the protocol
 * frame (crossnote.h) when the struct satisfies exactly one protocol. Emitted
 * ahead of velo_cgproto_copy__rec, which asks it first. */
static void
emit_native_refuse(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *sd = cg->prog->items.items[i];
        if (struct_decl_refusal_capable(cg, sd)) {
            emit_refuse_head(cg, seq, sd);
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    }
    cx_push(cg, seq,
            cx_text(cg, "static bool velo_cgrefuse_proto(velo_cgproto velo__v, "
                        "velo_lang_cross_walk_t *velo__w);\n\n"));
    cx_write(cg, seq);
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *sd = cg->prog->items.items[i];
        if (struct_decl_refusal_capable(cg, sd)) {
            emit_refuse_check(cg, sd);
        }
    }
    seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "static bool\nvelo_cgrefuse_proto(velo_cgproto "
                        "velo__v, velo_lang_cross_walk_t *velo__w)\n{\n"
                        "    if (velo__v.velo__obj == NULL) {\n"
                        "        return false;\n    }\n"
                        "    switch (velo__v.velo__tag) {\n"));
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *sd = cg->prog->items.items[i];
        if (!struct_decl_refusal_capable(cg, sd) ||
            struct_is_sum_variant(cg, sd)) {
            continue; /* a sum's variant carries no protocol frame */
        }
        const velo_ast_node_t *proto = refusal_protocol_of(cg, sd);
        cx_push(
            cg, seq,
            cx_textf(cg, "    case %d:\n        if (", struct_index(cg, sd)));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, sd->mod_id, sd,
                             "velo_cgrefuse_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "((const struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, sd->mod_id, sd, NULL,
                             NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *)velo__v.velo__obj, velo__w)) {\n"));
        if (proto != NULL) {
            uint32_t plen = 0;
            const char *pname = velo_ast_struct_note_name(proto, &plen);
            uint32_t slen = 0;
            const char *sname = velo_ast_struct_note_name(sd, &slen);
            cx_push(cg, seq,
                    cx_textf(cg,
                             "            velo_lang_cross_close(velo__w, "
                             "\"%.*s\", %zu, \"%.*s\", %zu);\n",
                             (int)plen, pname, (size_t)plen, (int)slen, sname,
                             (size_t)slen));
        }
        cx_push(cg, seq,
                cx_text(cg, "            return true;\n        }\n"
                            "        return false;\n"));
    }
    cx_push(cg, seq,
            cx_text(cg, "    default:\n        return false;\n    }\n}\n\n"));
    cx_write(cg, seq);
}

/* The cgproto boundary deep-copy `velo_cgproto_copy(velo_arena_t *,
 * velo_cgproto)`: a NULL-safe TAG-DISPATCH that clones the obj struct behind a
 * sum's variant OR a protocol's implementor into @p arena via its
 * velo_cguser_<S>___I___copy, so a spawned child owns a private copy of a
 * sum/protocol arg rather than a borrow that dangles when the parent's arena is
 * freed. struct_index is program-wide, so ONE switch over every
 * boundary-copyable struct serves every sum AND protocol (mirrors the protocol
 * method-dispatch helper). A None value ({tag, NULL}) copies to itself.
 *
 * JL-S3: emits the __rec WORKER first — the tag-dispatch above,
 * threading a `velo__seen` src->copy map (DEC-JL-2/3) — then the public
 * `velo_cgproto_copy` as a thin wrapper that seeds a fresh map and calls it,
 * exactly as emit_native_struct_copy_graph's wrapper/worker pair does for a
 * struct edge. A variant/implementor that is itself a GRAPH node
 * (struct_is_graph_node) dispatches to its OWN __rec worker, threading the
 * SAME map, so a struct reached through a struct edge AND this cgproto edge
 * copies exactly once, a cycle closing back through this sum terminates,
 * and a value SHARED across two slots of a bare crossing List[<sum>] (no
 * enclosing struct at all) still copies once — struct_is_cgproto_variant
 * makes every actual sum variant / protocol satisfier a graph node
 * regardless of whether a struct field ever carries it, which is what this
 * switch's shared-obj cases need (review finding, a struct that
 * reaches this switch but belongs to NO sum/protocol at all — reachable only
 * some other way, e.g. a plain struct arg elsewhere in the program — can
 * still be flat, since it can never actually be this obj at run time; that
 * case's __rec-vs-flat choice is therefore moot, not a correctness
 * decision). */
void
emit_native_sum_copy(cg_t *cg)
{
    bool refuses = program_has_refusal_capable(cg);
    if (refuses) {
        emit_native_refuse(cg);
        cx_node_t *arm = cx_seq(cg);
        cx_push(cg, arm,
                cx_text(cg, "static inline velo_cgproto\n"
                            "velo_cgcross_arm_proto(velo_cgproto velo__v)\n"
                            "{\n    velo_cgcross_open(true);\n"
                            "    return velo__v;\n}\n\n"
                            "static inline velo_cgproto\n"
                            "velo_cgcross_arm_deep_proto(velo_cgproto "
                            "velo__v)\n"
                            "{\n    velo_cgcross_open(false);\n"
                            "    return velo__v;\n}\n\n"
                            "static inline velo_cgproto\n"
                            "velo_cgcross_deep_proto(velo_cgproto velo__v, "
                            "velo_error_code_t *velo__err)\n"
                            "{\n    velo_cgcross_deep_close(velo__err);\n"
                            "    return velo__v;\n}\n\n"));
        cx_write(cg, arm);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "static velo_cgproto\n"
                        "velo_cgproto_copy__rec(velo_arena_t *velo__arena, "
                        "velo_cgproto velo__self, velo_cgdict_ii *velo__seen)"
                        "\n{\n"
                        "    if (velo__self.velo__obj == NULL) {\n"
                        "        return velo__self;\n"
                        "    }\n"));
    if (refuses) {
        /* A value holding a File / Socket is refused, per value, before any
         * copy: the crossing's emitter reads the note after the copy. */
        cx_push(cg, seq,
                cx_text(cg, "    if (velo_cgrefuse_proto(velo__self, "
                            "&tl_velo_cg_cross)) {\n"
                            "        return velo__self;\n    }\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    switch (velo__self.velo__tag) {\n"));
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *sd = cg->prog->items.items[i];
        /* A GENERIC struct is skipped: a sum variant / protocol implementor —
         * the obj a velo_cgproto carries — is always a CONCRETE struct, never a
         * generic instantiation, so a generic never reaches this tag-dispatch.
         * Emitting a case for it would spell the UNMANGLED velo_user_<S> /
         * velo_cguser_<S>___I___copy, which a multiply-instantiated generic
         * does not have (only its ___G___<t> variants) — a compile error. (A
         * single-inst generic's unmangled name does exist, but it is still not
         * a cgproto obj, so skip every generic uniformly.) */
        if (sd->kind != VELO_AST_STRUCT_DECL || decl_is_extern(sd) ||
            struct_decl_is_generic(sd) ||
            !(struct_decl_boundary_copyable(cg, sd) ||
              struct_decl_refusal_capable(cg, sd))) {
            continue;
        }
        bool graph = struct_is_graph_node(cg, sd);
        cx_push(cg, seq,
                cx_textf(cg,
                         "    case %d:\n        return (velo_cgproto){"
                         ".velo__tag = velo__self.velo__tag, .velo__obj = ",
                         struct_index(cg, sd)));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_copy_cname, sd->mod_id, sd, NULL, NULL,
                             0, NULL));
        if (graph) {
            cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec"));
        }
        cx_push(cg, seq, cx_text(cg, "(velo__arena, (const struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, sd->mod_id, sd, NULL,
                             NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *)velo__self.velo__obj"));
        if (graph) {
            cx_push(cg, seq, cx_text(cg, ", velo__seen"));
        }
        cx_push(cg, seq, cx_text(cg, ")};\n"));
    }
    cx_push(
        cg, seq,
        cx_text(cg, "    default:\n        return velo__self;\n    }\n}\n\n"));
    cx_push(cg, seq,
            cx_text(cg, "static velo_cgproto\n"
                        "velo_cgproto_copy(velo_arena_t *velo__arena, "
                        "velo_cgproto velo__self)\n{\n"
                        "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"
                        "    return velo_cgproto_copy__rec(velo__arena, "
                        "velo__self, velo__seen);\n}\n\n"));
    cx_write(cg, seq);
}

/* `velo_cgproto_shallow(arena, v)`: the SHALLOW copy `x.copy()`
 * of a sum / protocol value reaches. The same tag-dispatch shape as
 * velo_cgproto_copy__rec, but each case clones only the RECORD behind the
 * variant / implementor (velo_cgstruct_shallow: a memcpy into a fresh
 * allocation of that struct's size and alignment) -- its fields stay the
 * original's objects, no seen map, no per-struct copy fn. struct_index is
 * program-wide, so one switch serves every sum AND protocol; a generic struct
 * is skipped for the reason emit_native_sum_copy gives. A None value
 * ({tag, NULL}) copies to itself. Emitted only when program_needs_proto_shallow
 * says a `.copy()` of a sum / protocol exists. */
void
emit_native_proto_shallow(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "static velo_cgproto\n"
                        "velo_cgproto_shallow(velo_arena_t *velo__arena, "
                        "velo_cgproto velo__self)\n{\n"
                        "    if (velo__self.velo__obj == NULL) {\n"
                        "        return velo__self;\n"
                        "    }\n"
                        "    switch (velo__self.velo__tag) {\n"));
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *sd = cg->prog->items.items[i];
        if (sd->kind != VELO_AST_STRUCT_DECL || decl_is_extern(sd) ||
            struct_decl_is_generic(sd)) {
            continue;
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         "    case %d:\n        return (velo_cgproto){"
                         ".velo__tag = velo__self.velo__tag, .velo__obj = "
                         "velo_cgstruct_shallow(velo__arena, "
                         "velo__self.velo__obj, sizeof(struct ",
                         struct_index(cg, sd)));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, sd->mod_id, sd, NULL,
                             NULL, 0, NULL));
        cx_push(cg, seq,
                cx_textf(cg, "), %u)};\n", struct_requested_align(sd)));
    }
    cx_push(
        cg, seq,
        cx_text(cg, "    default:\n        return velo__self;\n    }\n}\n\n"));
    cx_write(cg, seq);
}

/* Emit `velo_cglist_proto_dup` (LG-S6/DEC-LG-8): the per-element deep copy a
 * List[<sum/protocol>] uses to cross a task boundary — container_dup_fn names
 * it for a CT_LIST_I64 whose element ctype is cgproto, so it is the ONE
 * routing point the spawn-arg snapshot, the await/select-result fulfill, the
 * channel send, and the (non-graph) struct-field copy all reach (they already
 * call container_dup_fn; nothing at those sites changes). Unlike
 * velo_cglist_i64_dup's raw slot copy, each source slot is DEREFERENCED
 * (velo_cgproto_slot_get, which already treats a 0/OOM-latched slot as None),
 * its pair deep-copied into the DESTINATION arena via velo_cgproto_copy__rec
 * (tag-dispatch to the variant/implementor's velo_cguser_<S>___I___copy,
 * threading `velo__seen`), and the copy re-minted into a FRESH cell there
 * (velo_cgproto_cell) — never the source cell pointer, which would dangle the
 * instant the source arena is freed (the UAF the boundary gate declined this
 * shape to avoid before LG-S6). Emitted after velo_cgproto_copy, which it
 * calls; NULL-safe, and OOM degrades the same way every velo_cg*_dup does
 * (velo_cglist_i64_new / _append return the shared OOM sentinel list on an
 * allocation failure, and a NULL cell reads back as the None pair on the next
 * access — no separate fault path needed here).
 *
 * JL-S3: __rec, threading `velo__seen` through velo_cgproto_
 * copy__rec per element so an element shared with (or cyclic through) another
 * field/element copies once instead of a fresh copy per call; the public
 * `velo_cglist_proto_dup` seeds a fresh map, mirroring velo_cgproto_copy's own
 * wrapper/worker split. */
void
emit_native_proto_list_dup(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "static velo_list_i64 *\n"
                        "velo_cglist_proto_dup__rec(velo_arena_t *velo__arena, "
                        "const velo_list_i64 *velo__s, velo_cgdict_ii "
                        "*velo__seen)\n"
                        "{\n"
                        "    if (velo__s == NULL) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    velo_list_i64 *velo__hit = (velo_list_i64 *)"
                        "velo_cgseen_get(velo__seen, velo__s);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return velo__hit;\n"
                        "    }\n"
                        "    velo_list_i64 *velo__r = velo_cglist_i64_new("
                        "velo__arena, (const int64_t *)0, 0);\n"
                        "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__s, velo__r);\n"
                        "    for (int64_t velo__k = 0; velo__k < "
                        "velo__s->velo__len; velo__k++) {\n"
                        "        velo_cgproto velo__e = velo_cgproto_slot_get("
                        "velo__s->velo__items[velo__k]);\n"
                        "        velo_cgproto velo__ec = "
                        "velo_cgproto_copy__rec(velo__arena, velo__e, "
                        "velo__seen);\n"
                        "        velo_cglist_i64_append(velo__arena, velo__r, "
                        "(int64_t)velo_cgproto_cell(velo__arena, velo__ec));\n"
                        "    }\n"
                        "    return velo__r;\n"
                        "}\n\n"));
    cx_push(cg, seq,
            cx_text(cg, "static velo_list_i64 *\n"
                        "velo_cglist_proto_dup(velo_arena_t *velo__arena, "
                        "const velo_list_i64 *velo__s)\n{\n"
                        "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"
                        "    return velo_cglist_proto_dup__rec(velo__arena, "
                        "velo__s, velo__seen);\n}\n\n"));
    /* The DICT twins: the same per-value re-mint, one source
     * dict recorded in the SAME map before its values recurse, so a sum
     * reached back through the dict (Env.vars -> Closure -> Env) terminates
     * and a dict shared between two paths copies once. Keys are duped (str)
     * or copied (int) by the dict's own entry helpers. */
    cx_push(cg, seq,
            cx_text(cg, "static velo_cgdict *\n"
                        "velo_cgdict_si_proto_dup__rec(velo_arena_t "
                        "*velo__arena, const velo_cgdict *velo__s, "
                        "velo_cgdict_ii *velo__seen)\n"
                        "{\n"
                        "    if (velo__s == NULL) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    velo_cgdict *velo__hit = (velo_cgdict *)"
                        "velo_cgseen_get(velo__seen, velo__s);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return velo__hit;\n"
                        "    }\n"
                        "    velo_cgdict *velo__r = velo_cgdict_new("
                        "velo__arena, (velo_cgstr **)0, (const int64_t *)0, "
                        "0);\n"
                        "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__s, velo__r);\n"
                        "    for (int64_t velo__k = 0; velo__k < "
                        "velo__s->velo__len; velo__k++) {\n"
                        "        velo_cgproto velo__e = velo_cgproto_slot_get("
                        "velo__s->velo__values[velo__k]);\n"
                        "        velo_cgproto velo__ec = "
                        "velo_cgproto_copy__rec(velo__arena, velo__e, "
                        "velo__seen);\n"
                        "        velo_cgdict_copy_entry(velo__arena, velo__r, "
                        "velo__s, velo__k, (int64_t)velo_cgproto_cell("
                        "velo__arena, velo__ec));\n"
                        "    }\n"
                        "    return velo__r;\n"
                        "}\n\n"
                        "static velo_cgdict *\n"
                        "velo_cgdict_si_proto_dup(velo_arena_t *velo__arena, "
                        "const velo_cgdict *velo__s)\n{\n"
                        "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"
                        "    return velo_cgdict_si_proto_dup__rec(velo__arena, "
                        "velo__s, velo__seen);\n}\n\n"
                        "static velo_cgdict_ii *\n"
                        "velo_cgdict_ii_proto_dup__rec(velo_arena_t "
                        "*velo__arena, const velo_cgdict_ii *velo__s, "
                        "velo_cgdict_ii *velo__seen)\n"
                        "{\n"
                        "    if (velo__s == NULL) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    velo_cgdict_ii *velo__hit = (velo_cgdict_ii *)"
                        "velo_cgseen_get(velo__seen, velo__s);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return velo__hit;\n"
                        "    }\n"
                        "    velo_cgdict_ii *velo__r = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"
                        "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__s, velo__r);\n"
                        "    for (int64_t velo__k = 0; velo__k < "
                        "velo__s->velo__len; velo__k++) {\n"
                        "        velo_cgproto velo__e = velo_cgproto_slot_get("
                        "velo__s->velo__values[velo__k]);\n"
                        "        velo_cgproto velo__ec = "
                        "velo_cgproto_copy__rec(velo__arena, velo__e, "
                        "velo__seen);\n"
                        "        velo_cgdict_ii_set(velo__arena, velo__r, "
                        "velo__s->velo__keys[velo__k], (int64_t)"
                        "velo_cgproto_cell(velo__arena, velo__ec));\n"
                        "    }\n"
                        "    return velo__r;\n"
                        "}\n\n"
                        "static velo_cgdict_ii *\n"
                        "velo_cgdict_ii_proto_dup(velo_arena_t *velo__arena, "
                        "const velo_cgdict_ii *velo__s)\n{\n"
                        "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"
                        "    return velo_cgdict_ii_proto_dup__rec(velo__arena, "
                        "velo__s, velo__seen);\n}\n\n"));
    cx_write(cg, seq);
}
