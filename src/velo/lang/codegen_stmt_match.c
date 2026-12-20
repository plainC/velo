/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_stmt_match.c
 * @brief C backend, statement lowering: `match`.
 *
 * The pattern tests and bindings per subject shape (int, str, list, tuple,
 * dict, struct, sum / protocol, error union) and lower_native_match.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/type.h"

/* The C boolean testing a single arm's pattern against the int subject temp
 * velo__match<seq>: `1` for a wildcard/capture (always), `== literal`, or the
 * or-ed alternatives — a dead literal (a cross-enum member, or `None` over
 * a narrowed scalar) folds to a constant `0` instead
 * (native_pattern_lit_dead), and a dead alternative drops out of the or
 * (native_or_alt_dead), never a comparison. Shared with the async match emitter
 * (declared in codegen_stmt_internal.h). */
cx_node_t *
lower_int_pattern_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                       unsigned seq_id)
{
    switch (pat->aux) {
    case VELO_AST_PAT_LITERAL: {
        if (native_pattern_lit_dead(pat)) {
            return cx_text(cg, "0"); /* provably never matches */
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_textf(cg, "velo__match%u == ", seq_id));
        cx_push(cg, seq, lower_native_expr(cg, mod, pat->a));
        return seq;
    }
    case VELO_AST_PAT_OR: {
        cx_node_t *seq = cx_seq(cg);
        bool any_live = false;
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (native_or_alt_dead(alt)) {
                /* A dead alternative contributes nothing — no `||`
                 * joint either, or an all-dead or-pattern would leave a
                 * stray leading one. */
                continue;
            }
            if (any_live) {
                cx_push(cg, seq, cx_text(cg, " || "));
            }
            any_live = true;
            if (alt->aux == VELO_AST_PAT_WILDCARD) {
                cx_push(cg, seq, cx_text(cg, "1"));
            } else {
                cx_push(cg, seq, cx_textf(cg, "velo__match%u == ", seq_id));
                cx_push(cg, seq, lower_native_expr(cg, mod, alt->a));
            }
        }
        if (!any_live) {
            /* Every alternative was a dead literal: the whole
             * arm never matches (mirrors the VM's compiler.c PAT_OR arm,
             * which leaves matched_chain unpatched in the same shape). */
            cx_push(cg, seq, cx_text(cg, "0"));
        }
        return cx_paren(cg, seq);
    }
    default: /* WILDCARD / CAPTURE — matches anything. */
        return cx_text(cg, "1");
    }
}

/* A str pattern as a C condition over the subject temp: a literal (or each
 * live or-alternative) compares by VALUE via velo_cgstr_eq; a wildcard is
 * 1; a dead alternative (native_or_alt_dead) drops out, and an all-dead or is
 * `0`. The
 * gate refuses captures for a str subject (mistyped local), so no capture
 * arm exists here — gate and emitter must agree (CLAUDE.md). Shared with the
 * async match emitter (declared in codegen_stmt_internal.h). */
cx_node_t *
lower_str_pattern_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                       unsigned seq_id)
{
    switch (pat->aux) {
    case VELO_AST_PAT_LITERAL: {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_textf(cg, "velo_cgstr_eq(velo__match%u, ", seq_id));
        cx_push(cg, seq, lower_native_expr(cg, mod, pat->a));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    case VELO_AST_PAT_OR: {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "("));
        bool any_live = false;
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (native_or_alt_dead(alt)) {
                continue; /* `None` over a narrowed str: no test */
            }
            if (any_live) {
                cx_push(cg, seq, cx_text(cg, " || "));
            }
            any_live = true;
            if (alt->aux == VELO_AST_PAT_WILDCARD) {
                cx_push(cg, seq, cx_text(cg, "1"));
            } else {
                cx_push(cg, seq,
                        cx_textf(cg, "velo_cgstr_eq(velo__match%u, ", seq_id));
                cx_push(cg, seq, lower_native_expr(cg, mod, alt->a));
                cx_push(cg, seq, cx_text(cg, ")"));
            }
        }
        if (!any_live) {
            cx_push(cg, seq, cx_text(cg, "0"));
        }
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    default: /* WILDCARD — matches anything. */
        return cx_text(cg, "1");
    }
}

/* The C spelling of a match-pattern CAPTURE's store site: bind
 * @p cap at the identity the checker stamped on it (cap->rtype), through the
 * SAME name-allocation engine a LET/ASSIGN binding uses (cg_alloc_bind), then
 * return its spelling. This is the write-side twin of match_capture_type /
 * rebind_probe_visit's own MATCH_CASE handling — all three read cap->rtype
 * through tsubst_resolve + ctype_of_type the same way, so they cannot
 * disagree on what a capture's C variable is. Before this, every one of the
 * nine capture call sites below wrote a bare `cx_ident`/`cg_alloc_use` (a
 * READ, never a bind) through whichever declaration collect_locals happened
 * to emit first for the bare name — correct only when nothing else claims
 * that name at another type. Routing the STORE through cg_alloc_bind gives a
 * capture that shadows a live local of another type (or a second capture of
 * one name at another type) its own (name, identity) C variable,
 * exactly like a rebound LET, and lets local_sync_alloc_unsupported admit the
 * combination instead of declining it.
 *
 * Inside a FRAME (an async task's run_fn, a lazy generator's step fn)
 * cg_alloc_bind resolves the capture to the frame member
 * its identity lives in (cg_alloc_frame_bind) -- the SAME member a read of
 * the name three statements later (possibly past a park) resolves to. The
 * park-bearing goto-match machines (codegen_async_branch.c) store through
 * this one function too, so every capture write site agrees. */
cx_node_t *
lower_match_capture_target(cg_t *cg, const velo_ast_node_t *cap)
{
    const struct velo_lang_type *lt =
        cap->rtype != NULL ? tsubst_resolve(cap->rtype) : NULL;
    cg_ctype_t ct = ctype_of_type(lt);
    const velo_ast_node_t *sdecl = lt != NULL ? lt->sdecl : NULL;
    cg_alloc_t *ba = cg_alloc_bind(cg, cap->text, cap->text_len, ct, sdecl, lt);
    return cg_alloc_spelling(cg, ba, cap->text, cap->text_len);
}

/* A matched arm's body followed by the jump past the remaining arms. */
static cx_node_t *
lower_match_arm_body(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                     unsigned seq_id)
{
    cx_node_t *seq = cx_seq(cg);
    cg->indent++;
    cx_push(cg, seq, lower_block_stmts_scoped(cg, mod, arm->c));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "goto velo__match%u_end;\n", seq_id));
    cg->indent--;
    return seq;
}

/* A DEAD literal arm of a monomorphized clone (the native twin of
 * compiler.c's pattern_never_matches fold): `if (0)` around the body. The
 * C compiler deletes it, but the arm's hoisted locals and the match's end
 * label stay referenced, so no -Wunused-* fires; its guard is not emitted. */
static cx_node_t *
lower_dead_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                     unsigned seq_id)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (0) {\n"));
    cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* An int-subject arm: bind a capture to the subject temp, then a single guarded
 * condition around the body. */
static cx_node_t *
lower_int_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                    unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, pat));
        cx_push(cg, seq, cx_textf(cg, " = velo__match%u;\n", seq_id));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_node_t *cond = lower_int_pattern_cond(cg, mod, pat, seq_id);
    cx_push(cg, seq, arm->b != NULL ? cond : cx_unparen(cond));
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_text(cg, " && ("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* A str-subject arm: a single guarded value-comparison condition around the
 * body. A bare-name capture (typed velo_cgstr*, cond `1`) binds the whole
 * subject, like the int arm. */
static cx_node_t *
lower_str_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                    unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, pat));
        cx_push(cg, seq, cx_textf(cg, " = velo__match%u;\n", seq_id));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_node_t *cond = lower_str_pattern_cond(cg, mod, pat, seq_id);
    cx_push(cg, seq, arm->b != NULL ? cond : cx_unparen(cond));
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_text(cg, " && ("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* A List[int]-subject arm: a wildcard matches any list; a sequence `[p0, …]`
 * tests the length (and any literal elements), binds its element captures, then
 * applies the guard. */
static cx_node_t *
lower_list_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                     unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_WILDCARD) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (1"));
        if (arm->b != NULL) {
            cx_push(cg, seq, cx_text(cg, " && ("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    /* Sequence (or an or of sequences): length (+ literal element) check,
     * then element captures. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq, lower_list_seq_cond(cg, mod, pat, seq_id));
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cg->indent++;
    lower_list_seq_binds(cg, mod, seq, pat, seq_id);
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* Where a struct pattern's fields are read from: the match
 * subject (`any`/protocol: a tagged cell whose obj is cast to the pattern's
 * struct; a concrete struct subject: the temp IS the pointer), then the chain
 * of NESTED struct fields walked so far (`->a->b`; through a sum / protocol
 * field, `((struct V *)<prefix>->a.velo__obj)`). One accessor builds the
 * C text for every conjunct and every capture bind, so the test and the read
 * can never disagree about the path. */
struct tuple_loc;
typedef struct pat_acc {
    bool tagged;                 /* the subject is a velo_cgproto cell */
    unsigned seq_id;             /* the match's temp number */
    const velo_ast_node_t *root; /* the subject pattern's struct decl */
    const velo_ast_node_t
        *path[VELO_CG_PAT_MAX_DEPTH]; /* nested field decls walked */
    /* A step through a sum / protocol valued field: the variant struct the
     * cell's object is cast to; NULL for a plain struct-pointer field. */
    const velo_ast_node_t *path_cast[VELO_CG_PAT_MAX_DEPTH];
    size_t depth;
    /* Non-NULL: the root struct lives at a tuple position instead of at the
     * match subject (a struct pattern at a tuple position); @c tagged is then
     * false and @c root is the struct the position holds. */
    const struct tuple_loc *tup;
    /* Non-NULL: no struct at all -- the tuple lives at a list-represented
     * subject's element, whose value @c at's builder spells (a mixed tuple
     * under a List subject, lower_list_tuple_elem_conds). */
    const cg_seq_base_t *at;
} pat_acc_t;

/* One position of a tuple, where a struct pattern's root struct lives: the
 * tuple at (@c acc, @c field, @c suffix) -- as lower_tuple_pat_base spells it
 * -- and its @c pos-th member, a sum / protocol cell (@c cell) or a struct
 * pointer. */
typedef struct tuple_loc {
    unsigned seq_id;
    const pat_acc_t *acc;
    const velo_ast_node_t *field;
    char suffix[160];
    size_t pos;
    bool cell;
} tuple_loc_t;

static cx_node_t *lower_tuple_pat_base(cg_t *cg, unsigned seq_id,
                                       const pat_acc_t *acc,
                                       const velo_ast_node_t *field,
                                       const char *suffix);

/* The C value at tuple position @p tl: `<tuple base>.velo__p<pos>`. One
 * spelling for the test (lower_tuple_struct_conds) and the root accessor
 * (lower_pat_base). */
static cx_node_t *
lower_tuple_loc(cg_t *cg, const tuple_loc_t *tl)
{
    cx_node_t *at = cx_seq(cg);
    cx_push(
        cg, at,
        lower_tuple_pat_base(cg, tl->seq_id, tl->acc, tl->field, tl->suffix));
    cx_push(cg, at, cx_textf(cg, ".velo__p%zu", tl->pos));
    return at;
}

/* The struct-pointer expression at @p acc's current depth (no trailing field):
 * the cast subject for a tagged root, the temp for a concrete root, then one
 * `->field` per nested step (a cell field steps through its object cast to
 * the variant). A root at a tuple position (acc->tup) starts from that
 * member instead of the match subject. */
static cx_node_t *
lower_pat_base(cg_t *cg, const pat_acc_t *acc)
{
    cx_node_t *seq = cx_seq(cg);
    if (acc->tup != NULL) {
        const tuple_loc_t *tl = acc->tup;
        cx_node_t *at = lower_tuple_loc(cg, tl);
        if (tl->cell) {
            cx_push(cg, seq, cx_text(cg, "((struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, 0, acc->root, NULL,
                                 NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *)"));
            cx_push(cg, seq, at);
            cx_push(cg, seq, cx_text(cg, ".velo__obj)"));
        } else {
            cx_push(cg, seq, at);
        }
    } else if (acc->tagged) {
        cx_push(cg, seq, cx_text(cg, "((struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, 0, acc->root, NULL, NULL,
                             0, NULL));
        cx_push(cg, seq,
                cx_textf(cg, " *)velo__match%u.velo__obj)", acc->seq_id));
    } else {
        cx_push(cg, seq, cx_textf(cg, "velo__match%u", acc->seq_id));
    }
    for (size_t d = 0; d < acc->depth; d++) {
        if (acc->path_cast[d] != NULL) {
            /* `((struct V *)<prefix>-><field>.velo__obj)` */
            cx_node_t *outer = cx_seq(cg);
            cx_push(cg, outer, cx_text(cg, "((struct "));
            cx_push(cg, outer,
                    cx_delegate2(cg, cx_emit_struct_cname, 0, acc->path_cast[d],
                                 NULL, NULL, 0, NULL));
            cx_push(cg, outer, cx_text(cg, " *)"));
            cx_node_t *inner = seq;
            cx_push(cg, outer, inner);
            cx_push(cg, outer, cx_text(cg, "->"));
            cx_push(cg, outer,
                    cx_ident(cg, acc->path[d]->text, acc->path[d]->text_len));
            cx_push(cg, outer, cx_text(cg, ".velo__obj)"));
            seq = outer;
            continue;
        }
        cx_push(cg, seq, cx_text(cg, "->"));
        cx_push(cg, seq,
                cx_ident(cg, acc->path[d]->text, acc->path[d]->text_len));
    }
    return seq;
}

/* One field read off the struct at @p acc's depth: `<base>-><field>`. */
static cx_node_t *
lower_pat_field(cg_t *cg, const pat_acc_t *acc, const velo_ast_node_t *field)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, lower_pat_base(cg, acc));
    cx_push(cg, seq, cx_text(cg, "->"));
    cx_push(cg, seq, cx_ident(cg, field->text, field->text_len));
    return seq;
}

/* The nested struct sub-pattern @p sub at @p field: the test that the field
 * holds that struct (a struct-pointer field is non-NULL; a sum / protocol
 * cell has an object AND the variant's tag), pushed on @p seq. */
static void
lower_pat_nested_test(cg_t *cg, uint16_t mod, cx_node_t *seq,
                      const pat_acc_t *acc, const velo_ast_node_t *field,
                      const velo_ast_node_t *sub)
{
    if (!ct_is_cgproto(ctype_of(sub))) {
        cx_push(cg, seq, lower_pat_field(cg, acc, field));
        cx_push(cg, seq, cx_text(cg, " != NULL"));
        return;
    }
    cx_push(cg, seq, lower_pat_field(cg, acc, field));
    cx_push(cg, seq, cx_text(cg, ".velo__obj != NULL && "));
    cx_push(cg, seq, lower_pat_field(cg, acc, field));
    cx_push(cg, seq,
            cx_textf(cg, ".velo__tag == %d",
                     struct_index(cg, pattern_struct_decl(cg, mod, sub))));
}

/* Step @p acc into the struct @p sub names at @p field (undone by depth--):
 * through the cell's object cast to the variant for a sum / protocol field. */
static void
push_pat_step(const cg_t *cg, uint16_t mod, pat_acc_t *acc,
              const velo_ast_node_t *field, const velo_ast_node_t *sub)
{
    assert(acc->depth < VELO_CG_PAT_MAX_DEPTH); /* the gate's depth cap */
    acc->path[acc->depth] = field;
    acc->path_cast[acc->depth] =
        ct_is_cgproto(ctype_of(sub)) ? pattern_struct_decl(cg, mod, sub) : NULL;
    acc->depth++;
}

/* Where a TUPLE pattern's value lives: the match subject itself
 * (@p acc NULL: the by-value temp `velo__match<id>`), one field of a struct
 * pattern's current struct (`case P((1, "a"), 7)`) or (@c acc->at) the value
 * a List element's slot read spells, then the chain
 * of nested tuple positions walked so far (`.velo__p0.velo__p1`). A tuple is
 * a by-value C struct, so a nested position is a member, never a pointer. One
 * builder for every conjunct and every bind, so the test and the read can
 * never disagree about the path. */
static cx_node_t *
lower_tuple_pat_base(cg_t *cg, unsigned seq_id, const pat_acc_t *acc,
                     const velo_ast_node_t *field, const char *suffix)
{
    cx_node_t *seq = cx_seq(cg);
    if (acc == NULL) {
        cx_push(cg, seq, cx_textf(cg, "velo__match%u", seq_id));
    } else if (acc->at != NULL) {
        cx_push(cg, seq, acc->at->fn(cg, acc->at->ctx));
    } else {
        cx_push(cg, seq, lower_pat_field(cg, acc, field));
    }
    cx_push(cg, seq, cx_textf(cg, "%s", suffix));
    return seq;
}

/* Position @p pos of the tuple at (@p acc, @p field, @p suffix), a list
 * pointer: the base of a sequence pattern there (cg_seq_base_t's @c fn). */
typedef struct {
    unsigned seq_id;
    const pat_acc_t *acc;
    const velo_ast_node_t *field;
    const char *suffix;
    size_t pos;
} tuple_list_loc_t;

static cx_node_t *
tuple_list_base(cg_t *cg, const void *ctx)
{
    const tuple_list_loc_t *tl = ctx;
    cx_node_t *seq = cx_seq(cg);
    cx_push(
        cg, seq,
        lower_tuple_pat_base(cg, tl->seq_id, tl->acc, tl->field, tl->suffix));
    cx_push(cg, seq, cx_textf(cg, ".velo__p%zu", tl->pos));
    return seq;
}

static void lower_tuple_pat_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                                  const velo_ast_node_t *pat, unsigned seq_id,
                                  const pat_acc_t *acc,
                                  const velo_ast_node_t *field,
                                  const char *suffix);
static void lower_tuple_pat_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                                  const velo_ast_node_t *pat, unsigned seq_id,
                                  const pat_acc_t *acc,
                                  const velo_ast_node_t *field,
                                  const char *suffix);

/* The test of LITERAL @p lit against position @p i of the tuple at (@p acc,
 * @p field, @p suffix): a str by value, a float as a real double, a cross-enum
 * literal folded to the constant `0`. */
static void
lower_tuple_lit_cmp(cg_t *cg, uint16_t mod, cx_node_t *seq,
                    const velo_ast_node_t *lit, size_t i, unsigned seq_id,
                    const pat_acc_t *acc, const velo_ast_node_t *field,
                    const char *suffix)
{
    if (native_pattern_lit_dead(lit)) {
        cx_push(cg, seq, cx_text(cg, "0")); /* provably never matches */
        return;
    }
    char pos[40];
    snprintf(pos, sizeof pos, ".velo__p%zu", i);
    if (pattern_is_none_literal(lit)) {
        cx_node_t *val = cx_seq(cg);
        cx_push(cg, val, lower_tuple_pat_base(cg, seq_id, acc, field, suffix));
        cx_push(cg, val, cx_textf(cg, "%s", pos));
        cx_push(cg, seq, lower_none_value_test(cg, lit, val));
        return;
    }
    bool is_str = ctype_of(lit->a) == CT_STRING;
    if (is_str) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_eq("));
    }
    cx_push(cg, seq, lower_tuple_pat_base(cg, seq_id, acc, field, suffix));
    cx_push(cg, seq, cx_textf(cg, "%s", pos));
    cx_push(cg, seq, cx_text(cg, is_str ? ", " : " == "));
    cx_push(cg, seq, lower_native_expr(cg, mod, lit->a));
    if (is_str) {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
}

/* Where an or-pattern's alternative sits in a tuple: position @p i of the
 * tuple at (@p acc, @p field, @p suffix); @p whole (i unused) when the
 * alternative is the whole tuple (an or-arm over a tuple subject, or over a
 * tuple-valued struct field). */
typedef struct {
    size_t i;
    unsigned seq_id;
    const pat_acc_t *acc;
    const velo_ast_node_t *field;
    const char *suffix;
    bool whole;
} tuple_alt_pos_t;

/* lower_or_alts_cond's test for one alternative at a tuple position: a
 * sequence alternative its own tuple conjuncts one level down, a literal its
 * test. Its binds are tuple_alt_binds'. */
static cx_node_t *
tuple_alt_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *alt, size_t idx,
               const void *ctx)
{
    (void)idx;
    const tuple_alt_pos_t *pos = ctx;
    cx_node_t *seq = cx_seq(cg);
    if (alt->aux == VELO_AST_PAT_SEQUENCE) {
        char deeper[160];
        if (pos->whole) {
            snprintf(deeper, sizeof deeper, "%s", pos->suffix);
        } else {
            snprintf(deeper, sizeof deeper, "%s.velo__p%zu", pos->suffix,
                     pos->i);
        }
        cx_push(cg, seq, cx_text(cg, "(1"));
        lower_tuple_pat_conds(cg, mod, seq, alt, pos->seq_id, pos->acc,
                              pos->field, deeper);
        cx_push(cg, seq, cx_text(cg, ")"));
    } else if (alt->aux == VELO_AST_PAT_LITERAL && !pos->whole) {
        lower_tuple_lit_cmp(cg, mod, seq, alt, pos->i, pos->seq_id, pos->acc,
                            pos->field, pos->suffix);
    } else {
        /* native_or_pos_ok / native_tuple_pattern_ok admit nothing else. */
        cg_fail(cg, alt, VELO_CG_UNSUPPORTED,
                "an or-pattern alternative at a tuple position has no test");
    }
    return seq;
}

/* lower_or_alt_binds' binds of one tuple alternative (a sequence: the
 * only alternative at a tuple position native_or_pos_ok lets bind). */
static void
tuple_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                const velo_ast_node_t *alt, const void *ctx)
{
    const tuple_alt_pos_t *pos = ctx;
    char deeper[160];
    if (pos->whole) {
        snprintf(deeper, sizeof deeper, "%s", pos->suffix);
    } else {
        snprintf(deeper, sizeof deeper, "%s.velo__p%zu", pos->suffix, pos->i);
    }
    lower_tuple_pat_binds(cg, mod, seq, alt, pos->seq_id, pos->acc, pos->field,
                          deeper);
}

/* ` && (<alt> || <alt> ...)` for an or-pattern @p orp at position @p i of the
 * tuple at (@p acc, @p field, @p suffix). */
static void
lower_tuple_or_cond(cg_t *cg, uint16_t mod, cx_node_t *seq,
                    const velo_ast_node_t *orp, size_t i, unsigned seq_id,
                    const pat_acc_t *acc, const velo_ast_node_t *field,
                    const char *suffix)
{
    tuple_alt_pos_t pos = {i, seq_id, acc, field, suffix, false};
    cx_push(cg, seq, cx_text(cg, " && "));
    cx_push(cg, seq, lower_or_alts_cond(cg, mod, orp, tuple_alt_cond, &pos));
}

static void lower_pat_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                            const velo_ast_node_t *pat,
                            const velo_ast_node_t *sd, pat_acc_t *acc);
static void lower_pat_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                            const velo_ast_node_t *pat,
                            const velo_ast_node_t *sd, pat_acc_t *acc);

/* The accessor @p sacc for struct pattern @p sub at position @p i of the
 * tuple at (@p acc, @p field, @p suffix), its location kept in @p loc (both
 * live as long as the caller's frame). */
static void
tuple_struct_acc(cg_t *cg, uint16_t mod, const velo_ast_node_t *sub, size_t i,
                 unsigned seq_id, const pat_acc_t *acc,
                 const velo_ast_node_t *field, const char *suffix,
                 tuple_loc_t *loc, pat_acc_t *sacc)
{
    *loc =
        (tuple_loc_t){seq_id, acc, field, {0}, i, ct_is_cgproto(ctype_of(sub))};
    snprintf(loc->suffix, sizeof loc->suffix, "%s", suffix);
    *sacc = (pat_acc_t){false,  seq_id, pattern_struct_decl(cg, mod, sub),
                        {NULL}, {NULL}, 0,
                        loc};
}

/* The test that position @p loc holds the struct @p sub names (a cell has an
 * object AND the variant's tag; a struct pointer is non-NULL), then the
 * pattern's own field conjuncts, pushed on @p seq. */
static void
lower_tuple_struct_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                         const velo_ast_node_t *sub, pat_acc_t *sacc)
{
    const tuple_loc_t *loc = sacc->tup;
    cx_push(cg, seq, lower_tuple_loc(cg, loc));
    if (loc->cell) {
        cx_push(cg, seq, cx_text(cg, ".velo__obj != NULL && "));
        cx_push(cg, seq, lower_tuple_loc(cg, loc));
        cx_push(cg, seq,
                cx_textf(cg, ".velo__tag == %d", struct_index(cg, sacc->root)));
    } else {
        cx_push(cg, seq, cx_text(cg, " != NULL"));
    }
    lower_pat_conds(cg, mod, seq, sub, sacc->root, sacc);
}

/* The `&&`-chained conjuncts of a sequence pattern @p pat over the tuple at
 * (@p acc, @p field, @p suffix): the checker proved every length equals the
 * arity, so only literal positions test (a str by value, a float as a real
 * double, a cross-enum literal folded to the constant `0`), and a nested
 * sequence recurses into its own tuple member. */
static void
lower_tuple_pat_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                      const velo_ast_node_t *pat, unsigned seq_id,
                      const pat_acc_t *acc, const velo_ast_node_t *field,
                      const char *suffix)
{
    for (size_t i = 0; i < pat->items.count; i++) {
        const velo_ast_node_t *sub = pat->items.items[i];
        if (sub->aux == VELO_AST_PAT_SEQUENCE && ctype_of(sub) == CT_LIST_I64) {
            tuple_list_loc_t tl = {seq_id, acc, field, suffix, i};
            cg_seq_base_t b = {0, tuple_list_base, &tl};
            cx_push(cg, seq, cx_text(cg, " && "));
            cx_push(cg, seq, lower_list_seq_cond_at(cg, mod, sub, &b));
            continue;
        }
        if (sub->aux == VELO_AST_PAT_SEQUENCE) {
            char deeper[160];
            snprintf(deeper, sizeof deeper, "%s.velo__p%zu", suffix, i);
            lower_tuple_pat_conds(cg, mod, seq, sub, seq_id, acc, field,
                                  deeper);
            continue;
        }
        if (sub->aux == VELO_AST_PAT_OR) {
            lower_tuple_or_cond(cg, mod, seq, sub, i, seq_id, acc, field,
                                suffix);
            continue;
        }
        if (sub->aux == VELO_AST_PAT_STRUCT) {
            tuple_loc_t loc;
            pat_acc_t sacc;
            tuple_struct_acc(cg, mod, sub, i, seq_id, acc, field, suffix, &loc,
                             &sacc);
            cx_push(cg, seq, cx_text(cg, " && ("));
            lower_tuple_struct_conds(cg, mod, seq, sub, &sacc);
            cx_push(cg, seq, cx_text(cg, ")"));
            continue;
        }
        if (sub->aux != VELO_AST_PAT_LITERAL) {
            continue;
        }
        cx_push(cg, seq, cx_text(cg, " && "));
        lower_tuple_lit_cmp(cg, mod, seq, sub, i, seq_id, acc, field, suffix);
    }
}

/* The capture binds of a sequence pattern, nested sequences and binding
 * or-patterns included -- run only after lower_tuple_pat_conds' condition
 * held. */
static void
lower_tuple_pat_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                      const velo_ast_node_t *pat, unsigned seq_id,
                      const pat_acc_t *acc, const velo_ast_node_t *field,
                      const char *suffix)
{
    for (size_t i = 0; i < pat->items.count; i++) {
        const velo_ast_node_t *sub = pat->items.items[i];
        char pos[40];
        snprintf(pos, sizeof pos, ".velo__p%zu", i);
        if (sub->aux == VELO_AST_PAT_SEQUENCE && ctype_of(sub) == CT_LIST_I64) {
            tuple_list_loc_t tl = {seq_id, acc, field, suffix, i};
            cg_seq_base_t b = {0, tuple_list_base, &tl};
            lower_list_seq_binds_at(cg, mod, seq, sub, &b);
        } else if (sub->aux == VELO_AST_PAT_SEQUENCE) {
            char deeper[160];
            snprintf(deeper, sizeof deeper, "%s%s", suffix, pos);
            lower_tuple_pat_binds(cg, mod, seq, sub, seq_id, acc, field,
                                  deeper);
        } else if (sub->aux == VELO_AST_PAT_OR) {
            tuple_alt_pos_t at = {i, seq_id, acc, field, suffix, false};
            lower_or_alt_binds(cg, mod, seq, sub, tuple_alt_cond,
                               tuple_alt_binds, &at);
        } else if (sub->aux == VELO_AST_PAT_STRUCT) {
            tuple_loc_t loc;
            pat_acc_t sacc;
            tuple_struct_acc(cg, mod, sub, i, seq_id, acc, field, suffix, &loc,
                             &sacc);
            lower_pat_binds(cg, mod, seq, sub, sacc.root, &sacc);
        } else if (sub->aux == VELO_AST_PAT_CAPTURE) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, lower_match_capture_target(cg, sub));
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq,
                    lower_tuple_pat_base(cg, seq_id, acc, field, suffix));
            cx_push(cg, seq, cx_textf(cg, "%s;\n", pos));
        }
    }
}

/* @ref lower_list_tuple_elem_conds (codegen_expr_internal.h). */
void
lower_list_tuple_elem_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                            const velo_ast_node_t *pat, const cg_seq_base_t *at)
{
    const pat_acc_t acc = {.at = at};
    lower_tuple_pat_conds(cg, mod, seq, pat, 0, &acc, NULL, "");
}

/* @ref lower_list_tuple_elem_binds (codegen_expr_internal.h). */
void
lower_list_tuple_elem_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                            const velo_ast_node_t *pat, const cg_seq_base_t *at)
{
    const pat_acc_t acc = {.at = at};
    lower_tuple_pat_binds(cg, mod, seq, pat, 0, &acc, NULL, "");
}

/* The condition of a tuple-subject pattern @p pat over velo__match<@p
 * seq_id>: `1` and the tuple conjuncts of a sequence, or -- an or of
 * sequences -- `(1 && c1 && c2) || (1 && c3)`, the ordinary conjuncts per
 * alternative ORed; a wildcard is `1`. Read by the sync tuple arm and the
 * goto one (lower_goto_tuple_arm_test). */
static cx_node_t *
lower_tuple_subject_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                         unsigned seq_id)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "1"));
    if (pat->aux == VELO_AST_PAT_SEQUENCE) {
        lower_tuple_pat_conds(cg, mod, seq, pat, seq_id, NULL, NULL, "");
    } else if (pat->aux == VELO_AST_PAT_OR) {
        tuple_alt_pos_t whole = {0, seq_id, NULL, NULL, "", true};
        cx_push(cg, seq, cx_text(cg, " && "));
        cx_push(cg, seq,
                lower_or_alts_cond(cg, mod, pat, tuple_alt_cond, &whole));
    }
    return seq;
}

/* The captures of a tuple-subject pattern once lower_tuple_subject_cond
 * held: a sequence's, or the matched or alternative's. */
static void
lower_tuple_subject_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                          const velo_ast_node_t *pat, unsigned seq_id)
{
    if (pat->aux == VELO_AST_PAT_SEQUENCE) {
        lower_tuple_pat_binds(cg, mod, seq, pat, seq_id, NULL, NULL, "");
    } else if (pat->aux == VELO_AST_PAT_OR) {
        tuple_alt_pos_t whole = {0, seq_id, NULL, NULL, "", true};
        lower_or_alt_binds(cg, mod, seq, pat, tuple_alt_cond, tuple_alt_binds,
                           &whole);
    }
}

/* @ref lower_goto_tuple_arm_test (codegen_stmt_internal.h). */
cx_node_t *
lower_goto_tuple_arm_test(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                          const velo_ast_node_t *guard, unsigned mid,
                          size_t alab)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (!("));
    cx_push(cg, seq, lower_tuple_subject_cond(cg, mod, pat, mid));
    cx_push(cg, seq, cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    lower_tuple_subject_binds(cg, mod, seq, pat, mid);
    if (guard != NULL) {
        /* after the binds: the guard may read a capture */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (!("));
        cx_push(cg, seq, lower_native_expr(cg, mod, guard));
        cx_push(cg, seq,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    }
    return seq;
}

/* A heterogeneous-tuple subject arm: the checker proved every sequence
 * pattern's length equals the arity ("can never match" otherwise), so there
 * is no length test — literal positions compare against their OWN typed
 * field (a str position by value, a float as a real double), captures read
 * the field directly. A by-value fork of lower_list_match_arm with the slot
 * machinery gone. UNLIKE a list's int64 slot, a tuple position keeps its OWN
 * C type (`velo__p<k>` is declared `enum <Name>` for an enum position), so a
 * cross-enum literal here (native_pattern_lit_dead) reaches the
 * identical `-Werror=enum-compare` hazard a plain enum SUBJECT does — folded
 * to the constant `0` (correctly false in this `&&`-chained condition, never
 * a comparison) rather than declining the whole match. */
static cx_node_t *
lower_tuple_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                      unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq, lower_tuple_subject_cond(cg, mod, pat, seq_id));
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cg->indent++;
    lower_tuple_subject_binds(cg, mod, seq, pat, seq_id);
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* @ref lower_dict_match_find (codegen_stmt_internal.h). */
cx_node_t *
lower_dict_match_find(cg_t *cg, uint16_t mod, cg_ctype_t dct,
                      const struct velo_lang_type *kt,
                      const velo_ast_node_t *key, const char *subj)
{
    cx_node_t *seq = cx_seq(cg);
    if (dct == CT_DICT_STRUCT) {
        char sfx[CG_CNAME_BUF_MAX];
        char pargs[96];
        kt = tsubst_resolve(kt);
        if (!keyed_helper_infix(cg, kt, sfx, sizeof sfx)) {
            cg_fail(cg, key, VELO_CG_UNSUPPORTED,
                    "a mapping pattern's key helper name is too long to lower "
                    "natively");
        }
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq,
                cx_textf(
                    cg, "velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL "find(%s, ",
                    sfx, subj));
        /* a `T | None` key's operand is the key's record */
        cx_push(cg, seq,
                kt != NULL && kt->kind == VELO_LT_OPTIONAL
                    ? lower_native_expr_to_t(cg, mod, key, CT_OPTIONAL, kt)
                    : lower_native_expr(cg, mod, key));
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
        return seq;
    }
    cx_push(
        cg, seq,
        cx_textf(cg, "%s(%s, ",
                 dct == CT_DICT_II ? "velo_cgdict_ii_find" : "velo_cgdict_find",
                 subj));
    cx_push(cg, seq, lower_native_expr(cg, mod, key));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* A native Dict subject arm (@p dct: CT_DICT_SI / CT_DICT_II, or a
 * composite-keyed CT_DICT_STRUCT): a wildcard matches any dict; a mapping
 * `{k: p, …}` finds each key (all must be present, plus any literal-value
 * checks), binds the value captures, then applies the guard. The key lookup
 * is lower_dict_match_find's. */
static cx_node_t *
lower_dict_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                     unsigned seq_id, cg_ctype_t dct,
                     const struct velo_lang_type *subj_t)
{
    const struct velo_lang_type *dt = tsubst_resolve(subj_t);
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_WILDCARD) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (1"));
        if (arm->b != NULL) {
            cx_push(cg, seq, cx_text(cg, " && ("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    /* Mapping: look each key up once. */
    size_t nkeys = pat->items.count / 2;
    for (size_t j = 0; j < nkeys; j++) {
        cx_push(cg, seq, cx_indent(cg));
        char subj[32];
        (void)snprintf(subj, sizeof subj, "velo__match%u", seq_id);
        cx_push(cg, seq, cx_textf(cg, "int64_t velo__mk%u_%zu = ", seq_id, j));
        cx_push(cg, seq,
                lower_dict_match_find(cg, mod, dct, dt != NULL ? dt->key : NULL,
                                      pat->items.items[2 * j], subj));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    /* Leading `1` keeps an empty mapping `{}` (matches any dict) valid C; all
     * keys must test present first, so a value read below has a valid index. */
    cx_push(cg, seq, cx_text(cg, "if (1"));
    for (size_t j = 0; j < nkeys; j++) {
        cx_push(cg, seq, cx_textf(cg, " && velo__mk%u_%zu >= 0", seq_id, j));
    }
    for (size_t j = 0; j < nkeys; j++) {
        const velo_ast_node_t *vp = pat->items.items[2 * j + 1];
        if (vp->aux == VELO_AST_PAT_LITERAL && native_pattern_lit_dead(vp)) {
            cx_push(cg, seq, cx_text(cg, " && 0")); /* never matches */
        } else if (pattern_is_none_literal(vp)) {
            cx_push(cg, seq, cx_text(cg, " && "));
            cx_node_t *slot = cx_seq(cg);
            cx_push(cg, slot, lower_slot_read_open(cg, mod, vp));
            cx_push(cg, slot,
                    cx_textf(cg, "velo__match%u->velo__values[velo__mk%u_%zu]",
                             seq_id, seq_id, j));
            cx_push(cg, slot, lower_slot_read_close(cg, vp));
            cx_push(cg, seq, lower_none_value_test(cg, vp, slot));
        } else if (vp->aux == VELO_AST_PAT_LITERAL) {
            cx_push(cg, seq,
                    cx_textf(cg,
                             " && velo__match%u->velo__values[velo__mk%u_%zu] "
                             "== ",
                             seq_id, seq_id, j));
            cx_push(cg, seq, lower_native_expr(cg, mod, vp->a));
        }
    }
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cg->indent++;
    for (size_t j = 0; j < nkeys; j++) {
        const velo_ast_node_t *vp = pat->items.items[2 * j + 1];
        if (vp->aux == VELO_AST_PAT_CAPTURE) {
            /* Read the value slot back as its typed value (float
             * bit-reinterpret, str/struct pointer cast), like the list element
             * bind. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, lower_match_capture_target(cg, vp));
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq, lower_slot_read_open(cg, mod, vp));
            cx_push(cg, seq,
                    cx_textf(cg, "velo__match%u->velo__values[velo__mk%u_%zu]",
                             seq_id, seq_id, j));
            cx_push(cg, seq, lower_slot_read_close(cg, vp));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    }
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* The test of LITERAL @p lit against @p field of the struct at @p acc: a str
 * by value (velo_cgstr_eq), every other admitted literal by `==`, a
 * cross-enum literal folded to the constant `0` (an enum field's C type is
 * `enum <Name>`, so comparing another enum's member is -Werror=enum-compare,
 * and the VM folds it to never-matching too). */
static cx_node_t *
lower_pat_field_lit_cmp(cg_t *cg, uint16_t mod, const pat_acc_t *acc,
                        const velo_ast_node_t *field,
                        const velo_ast_node_t *lit)
{
    if (native_pattern_lit_dead(lit)) {
        return cx_text(cg, "0"); /* provably never matches */
    }
    if (pattern_is_none_literal(lit)) {
        return lower_none_value_test(cg, lit, lower_pat_field(cg, acc, field));
    }
    bool is_str = ctype_of(lit->a) == CT_STRING;
    cx_node_t *seq = cx_seq(cg);
    if (is_str) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_eq("));
    }
    cx_push(cg, seq, lower_pat_field(cg, acc, field));
    cx_push(cg, seq, cx_text(cg, is_str ? ", " : " == "));
    cx_push(cg, seq, lower_native_expr(cg, mod, lit->a));
    if (is_str) {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    return seq;
}

/* A struct field an or-pattern's alternative tests: @p field of the struct
 * at @p acc. */
typedef struct {
    const pat_acc_t *acc;
    const velo_ast_node_t *field;
} pat_field_pos_t;

/* lower_or_alts_cond's test for one alternative at a struct field: a
 * sequence alternative (a tuple-valued field) its tuple conjuncts, a struct
 * alternative (a struct-valued field) its NULL test and its own conjuncts one
 * level down, a literal lower_pat_field_lit_cmp's test. */
static cx_node_t *
field_alt_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *alt, size_t idx,
               const void *ctx)
{
    const pat_field_pos_t *pos = ctx;
    if (alt->aux == VELO_AST_PAT_SEQUENCE) {
        tuple_alt_pos_t whole = {
            0, pos->acc->seq_id, pos->acc, pos->field, "", true};
        return tuple_alt_cond(cg, mod, alt, idx, &whole);
    }
    cx_node_t *seq = cx_seq(cg);
    if (alt->aux == VELO_AST_PAT_STRUCT) {
        pat_acc_t sub = *pos->acc;
        cx_push(cg, seq, cx_text(cg, "("));
        lower_pat_nested_test(cg, mod, seq, &sub, pos->field, alt);
        push_pat_step(cg, mod, &sub, pos->field, alt);
        lower_pat_conds(cg, mod, seq, alt, pattern_struct_decl(cg, mod, alt),
                        &sub);
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (alt->aux != VELO_AST_PAT_LITERAL) {
        /* native_pat_fields_ok admits nothing else. */
        cg_fail(cg, alt, VELO_CG_UNSUPPORTED,
                "an or-pattern alternative at a struct field has no test");
        return seq;
    }
    return lower_pat_field_lit_cmp(cg, mod, pos->acc, pos->field, alt);
}

/* lower_or_alt_binds' binds of one alternative at a struct field: a struct
 * alternative's fields one level down, a sequence alternative's tuple
 * positions. */
static void
field_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                const velo_ast_node_t *alt, const void *ctx)
{
    const pat_field_pos_t *pos = ctx;
    if (alt->aux == VELO_AST_PAT_SEQUENCE) {
        lower_tuple_pat_binds(cg, mod, seq, alt, pos->acc->seq_id, pos->acc,
                              pos->field, "");
        return;
    }
    if (alt->aux == VELO_AST_PAT_STRUCT) {
        pat_acc_t sub = *pos->acc;
        push_pat_step(cg, mod, &sub, pos->field, alt);
        lower_pat_binds(cg, mod, seq, alt, pattern_struct_decl(cg, mod, alt),
                        &sub);
    }
}

/* The `&&`-chained conjuncts a struct pattern @p pat (over struct decl @p sd)
 * adds to an arm's condition: each literal field compares, each NESTED struct
 * sub-pattern is null-tested (a `None` struct field holds no struct, so the
 * VM matches no arm there and an unguarded read would deref NULL) and then
 * recurses into its own fields. C's `&&` order puts every NULL test before
 * the read it protects. */
static void
lower_pat_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                const velo_ast_node_t *pat, const velo_ast_node_t *sd,
                pat_acc_t *acc)
{
    for (size_t i = 0; i < pat->items.count; i++) {
        const velo_ast_node_t *sub = pat->items.items[i];
        const velo_ast_node_t *field = sd->items.items[i];
        if (sub->aux == VELO_AST_PAT_LITERAL) {
            cx_push(cg, seq, cx_text(cg, " && "));
            cx_push(cg, seq, lower_pat_field_lit_cmp(cg, mod, acc, field, sub));
        } else if (sub->aux == VELO_AST_PAT_OR) {
            /* `P(1 | 2, ...)`, or over a tuple-valued field the sequence
             * alternatives: ORed, binding nothing. */
            pat_field_pos_t pos = {acc, field};
            cx_push(cg, seq, cx_text(cg, " && "));
            cx_push(cg, seq,
                    lower_or_alts_cond(cg, mod, sub, field_alt_cond, &pos));
        } else if (sub->aux == VELO_AST_PAT_SEQUENCE) {
            /* A tuple-valued field: by value, so no NULL test. */
            lower_tuple_pat_conds(cg, mod, seq, sub, acc->seq_id, acc, field,
                                  "");
        } else if (sub->aux == VELO_AST_PAT_STRUCT) {
            cx_push(cg, seq, cx_text(cg, " && "));
            lower_pat_nested_test(cg, mod, seq, acc, field, sub);
            push_pat_step(cg, mod, acc, field, sub);
            lower_pat_conds(cg, mod, seq, sub,
                            pattern_struct_decl(cg, mod, sub), acc);
            acc->depth--;
        }
    }
}

/* The capture binds of a struct pattern, nested sub-patterns included — run
 * only after lower_pat_conds' condition held, so every read is non-NULL. */
static void
lower_pat_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                const velo_ast_node_t *pat, const velo_ast_node_t *sd,
                pat_acc_t *acc)
{
    if (pat->b != NULL) {
        /* A variant pattern binds the struct pointer its test proved. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, pat->b));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq, lower_pat_base(cg, acc));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        const velo_ast_node_t *sub = pat->items.items[i];
        const velo_ast_node_t *field = sd->items.items[i];
        if (sub->aux == VELO_AST_PAT_CAPTURE) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, lower_match_capture_target(cg, sub));
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq, lower_pat_field(cg, acc, field));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        } else if (sub->aux == VELO_AST_PAT_SEQUENCE) {
            lower_tuple_pat_binds(cg, mod, seq, sub, acc->seq_id, acc, field,
                                  "");
        } else if (sub->aux == VELO_AST_PAT_OR) {
            pat_field_pos_t at = {acc, field};
            lower_or_alt_binds(cg, mod, seq, sub, field_alt_cond,
                               field_alt_binds, &at);
        } else if (sub->aux == VELO_AST_PAT_STRUCT) {
            push_pat_step(cg, mod, acc, field, sub);
            lower_pat_binds(cg, mod, seq, sub,
                            pattern_struct_decl(cg, mod, sub), acc);
            acc->depth--;
        }
    }
}

/* The whole test of struct pattern @p pat against the match subject
 * velo__match<@p seq_id>: a tagged (sum / protocol) subject needs a non-NULL
 * obj AND the pattern's tag (lower_any_match_arm says why both), a concrete
 * struct subject a non-NULL pointer; then the pattern's field conjuncts.
 * @p acc is set to the pattern's accessor root for the bind pass. */
static cx_node_t *
lower_struct_pat_test(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                      unsigned seq_id, bool tagged, pat_acc_t *acc)
{
    const velo_ast_node_t *sd = pattern_struct_decl(cg, mod, pat);
    cx_node_t *seq = cx_seq(cg);
    if (tagged) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo__match%u.velo__obj != NULL && "
                         "velo__match%u.velo__tag == %d",
                         seq_id, seq_id, struct_index(cg, sd)));
    } else {
        cx_push(cg, seq, cx_textf(cg, "velo__match%u != NULL", seq_id));
    }
    *acc = (pat_acc_t){tagged, seq_id, sd, {NULL}, {NULL}, 0};
    lower_pat_conds(cg, mod, seq, pat, sd, acc);
    return seq;
}

/* The test of a `None` literal pattern over the match subject
 * velo__match<@p seq_id>: a tagged (sum / protocol) subject holds no value
 * when its object is NULL (a None sum and a None struct widened into one
 * alike), a concrete struct subject when the pointer is. */
static cx_node_t *
lower_none_pat_test(cg_t *cg, unsigned seq_id, bool tagged)
{
    return cx_textf(cg,
                    tagged ? "velo__match%u.velo__obj == NULL"
                           : "velo__match%u == NULL",
                    seq_id);
}

/* The subject a struct-subject arm's or-pattern alternatives test. */
typedef struct {
    unsigned seq_id;
    bool tagged;
} struct_subj_t;

/* lower_or_alts_cond's test for one struct alternative over the match
 * subject: lower_struct_pat_test, parenthesized. Its binds are
 * struct_subj_alt_binds', which build their own accessor. */
static cx_node_t *
struct_subj_alt_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *alt,
                     size_t idx, const void *ctx)
{
    (void)idx;
    const struct_subj_t *subj = ctx;
    cx_node_t *seq = cx_seq(cg);
    if (pattern_is_none_literal(alt)) {
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_none_pat_test(cg, subj->seq_id, subj->tagged));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (alt->aux != VELO_AST_PAT_STRUCT) {
        /* native_any_pattern_ok admits nothing else. */
        cg_fail(cg, alt, VELO_CG_UNSUPPORTED,
                "an or-pattern alternative over a struct subject has no test");
        return seq;
    }
    pat_acc_t acc;
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(
        cg, seq,
        lower_struct_pat_test(cg, mod, alt, subj->seq_id, subj->tagged, &acc));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* lower_or_alt_binds' binds of one struct alternative over the match
 * subject: its fields, read through the alternative's own struct. */
static void
struct_subj_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                      const velo_ast_node_t *alt, const void *ctx)
{
    const struct_subj_t *subj = ctx;
    if (pattern_is_none_literal(alt)) {
        return; /* binds nothing */
    }
    const velo_ast_node_t *sd = pattern_struct_decl(cg, mod, alt);
    pat_acc_t acc = {subj->tagged, subj->seq_id, sd, {NULL}, {NULL}, 0};
    lower_pat_binds(cg, mod, seq, alt, sd, &acc);
}

/* The binds of a struct-subject arm's pattern @p pat once its condition
 * (lower_struct_arm_cond) held: a struct pattern's through @p acc / @p sd,
 * an or's (@p sd NULL, as lower_struct_arm_cond set it) through the matched
 * alternative. */
static void
lower_struct_arm_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                       const velo_ast_node_t *pat, unsigned seq_id, bool tagged,
                       pat_acc_t *acc, const velo_ast_node_t *sd)
{
    if (pattern_is_none_literal(pat)) {
        return; /* binds nothing */
    }
    if (sd == NULL) {
        assert(pat->aux == VELO_AST_PAT_OR);
        struct_subj_t subj = {seq_id, tagged};
        lower_or_alt_binds(cg, mod, seq, pat, struct_subj_alt_cond,
                           struct_subj_alt_binds, &subj);
        return;
    }
    lower_pat_binds(cg, mod, seq, pat, sd, acc);
}

/* The condition of a struct-subject arm whose pattern is a struct pattern or
 * an or of struct alternatives (@p *bind_sd set to the pattern's struct decl,
 * NULL for an or). */
static cx_node_t *
lower_struct_arm_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                      unsigned seq_id, bool tagged, pat_acc_t *acc,
                      const velo_ast_node_t **bind_sd)
{
    if (pat->aux == VELO_AST_PAT_OR) {
        struct_subj_t subj = {seq_id, tagged};
        *bind_sd = NULL;
        return lower_or_alts_cond(cg, mod, pat, struct_subj_alt_cond, &subj);
    }
    if (pattern_is_none_literal(pat)) {
        *bind_sd = NULL;
        return lower_none_pat_test(cg, seq_id, tagged);
    }
    cx_node_t *t = lower_struct_pat_test(cg, mod, pat, seq_id, tagged, acc);
    *bind_sd = acc->root;
    return t;
}

/* An `any`-subject arm: a wildcard matches anything, and so does a bare capture
 * (it binds the whole cell, a None value included); a struct
 * pattern tests the tag (+ any literal fields), casts the obj pointer, binds
 * the field captures, then applies the guard. */
static cx_node_t *
lower_any_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                    unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_WILDCARD || pat->aux == VELO_AST_PAT_CAPTURE) {
        if (pat->aux == VELO_AST_PAT_CAPTURE) {
            /* the capture aliases the subject cell (obj pointer
             * and tag copied, nothing duplicated — the VM binds the same
             * reference) and matches EVERY value, a None one included. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, lower_match_capture_target(cg, pat));
            cx_push(cg, seq, cx_textf(cg, " = velo__match%u;\n", seq_id));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (1"));
        if (arm->b != NULL) {
            cx_push(cg, seq, cx_text(cg, " && ("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    /* The tag alone does NOT prove the subject holds a struct — `obj != NULL`
     * is the other half, and it is load-bearing in two ways. A None sum built
     * from the None literal carries VELO_CGPROTO_NONE_TAG and would fail the
     * tag test anyway; but a None STRUCT widened into a sum (`d: Dog = None;
     * a: Animal = d`) keeps its variant's real tag and a NULL obj, so the tag
     * test PASSES and every field capture below then dereferences NULL. That
     * segfaulted where the VM simply matches no arm (a None sum holds no
     * variant, whatever tag it carries). */
    pat_acc_t acc;
    const velo_ast_node_t *sd = NULL;
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq,
            lower_struct_arm_cond(cg, mod, pat, seq_id, true, &acc, &sd));
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cg->indent++;
    lower_struct_arm_binds(cg, mod, seq, pat, seq_id, true, &acc, sd);
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* @ref lower_goto_any_arm_test (codegen_stmt_internal.h). */
cx_node_t *
lower_goto_any_arm_test(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                        const velo_ast_node_t *guard, unsigned mid, size_t alab,
                        bool tagged)
{
    cx_node_t *seq = cx_seq(cg);
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        /* the whole cell, a None value included (lower_any_match_arm) */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, pat));
        cx_push(cg, seq, cx_textf(cg, " = velo__match%u;\n", mid));
    }
    const velo_ast_node_t *sd = NULL;
    pat_acc_t acc;
    cx_push(cg, seq, cx_indent(cg));
    if (pat->aux == VELO_AST_PAT_WILDCARD || pat->aux == VELO_AST_PAT_CAPTURE) {
        cx_push(cg, seq, cx_text(cg, "if (!(1"));
    } else {
        /* Tagged: the tag AND a non-NULL obj, as lower_any_match_arm says
         * why; a concrete struct: a non-NULL pointer. */
        cx_push(cg, seq, cx_text(cg, "if (!("));
        cx_push(cg, seq,
                lower_struct_arm_cond(cg, mod, pat, mid, tagged, &acc, &sd));
    }
    cx_push(cg, seq, cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    if (pat->aux != VELO_AST_PAT_WILDCARD && pat->aux != VELO_AST_PAT_CAPTURE) {
        lower_struct_arm_binds(cg, mod, seq, pat, mid, tagged, &acc, sd);
    }
    if (guard != NULL) {
        /* after the binds: the guard may read a capture */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (!("));
        cx_push(cg, seq, lower_native_expr(cg, mod, guard));
        cx_push(cg, seq,
                cx_textf(cg, ")) goto velo__match%u_a%zu;\n", mid, alab));
    }
    return seq;
}

/* A CONCRETE-struct-subject arm (XG1): the degenerate one-variant form of
 * lower_any_match_arm — the checker already fixed the subject's type, so
 * a struct pattern needs NO tag test; what remains load-bearing is the
 * NULL guard (`p: P = None` holds no struct — the VM matches no struct
 * arm there, and an unguarded field bind would deref NULL: the exact
 * segfault class the any-arm's obj-NULL comment records). Literal fields
 * compare, captures bind by direct field read, then the guard applies. */
static cx_node_t *
lower_struct_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                       unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_WILDCARD) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (1"));
        if (arm->b != NULL) {
            cx_push(cg, seq, cx_text(cg, " && ("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        /* a bare capture (`case it:`) or a REFINEMENT capture
         * (`case Good as g:`), both admitted by cg_struct_capture_ok. The
         * struct pointer is bound whole -- a None subject too, exactly as the
         * VM binds it -- and any predicate is the arm's GUARD (for a
         * refinement the checker spliced it, `g != None`), so the one
         * predicate emission is the ordinary guard lowering. No NULL test of
         * its own: that is the guard's job, and a NULL one here would make
         * `case it:` and `where True` refinements diverge from the VM. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, pat));
        cx_push(cg, seq, cx_textf(cg, " = velo__match%u;\n", seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (1"));
        if (arm->b != NULL) {
            cx_push(cg, seq, cx_text(cg, " && ("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    pat_acc_t acc;
    const velo_ast_node_t *sd = NULL;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq,
            lower_struct_arm_cond(cg, mod, pat, seq_id, false, &acc, &sd));
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cg->indent++;
    lower_struct_arm_binds(cg, mod, seq, pat, seq_id, false, &acc, sd);
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* lower_or_alts_cond's test for one error-variant alternative of a fallible
 * subject: its tag (the `velo__is_err` conjunct is the caller's). */
static cx_node_t *
eu_alt_tag_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *alt, size_t idx,
                const void *ctx)
{
    (void)idx;
    const unsigned *mid = ctx;
    return cx_paren(
        cg, cx_textf(cg, "velo__match%u.velo__err.velo__tag == %d", *mid,
                     (int)struct_index(cg, pattern_struct_decl(cg, mod, alt))));
}

/* The captured fields of one error-variant struct pattern @p alt, read from
 * the tagged obj by position (the decl's field order). */
static void
eu_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq, const velo_ast_node_t *alt,
             const void *ctx)
{
    const unsigned *mid = ctx;
    const velo_ast_node_t *sd = pattern_struct_decl(cg, mod, alt);
    if (alt->b != NULL) {
        /* A variant pattern (`case Bad as b:`) binds the error object itself,
         * the pointer its tag test proved. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, alt->b));
        cx_push(cg, seq, cx_text(cg, " = (struct "));
        cx_push(
            cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, 0, sd, NULL, NULL, 0, NULL));
        cx_push(cg, seq,
                cx_textf(cg, " *)velo__match%u.velo__err.velo__obj;\n", *mid));
    }
    for (size_t i = 0; i < alt->items.count; i++) {
        const velo_ast_node_t *sub = alt->items.items[i];
        if (sub->aux != VELO_AST_PAT_CAPTURE) {
            continue;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, sub));
        cx_push(cg, seq, cx_text(cg, " = ((struct "));
        cx_push(
            cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, 0, sd, NULL, NULL, 0, NULL));
        cx_push(cg, seq,
                cx_textf(cg, " *)velo__match%u.velo__err.velo__obj)->", *mid));
        cx_push(cg, seq,
                cx_ident(cg, sd->items.items[i]->text,
                         sd->items.items[i]->text_len));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
}

/* @ref lower_eu_err_cond (codegen_expr_internal.h). */
cx_node_t *
lower_eu_err_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                  unsigned mid)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "velo__match%u.velo__is_err && ", mid));
    cx_push(cg, seq,
            pat->aux == VELO_AST_PAT_OR
                ? lower_or_alts_cond(cg, mod, pat, eu_alt_tag_cond, &mid)
                : eu_alt_tag_cond(cg, mod, pat, 0, &mid));
    return seq;
}

/* @ref lower_eu_err_binds (codegen_expr_internal.h). */
void
lower_eu_err_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                   const velo_ast_node_t *pat, unsigned mid)
{
    if (pat->aux == VELO_AST_PAT_OR) {
        lower_or_alt_binds(cg, mod, seq, pat, eu_alt_tag_cond, eu_alt_binds,
                           &mid);
        return;
    }
    eu_alt_binds(cg, mod, seq, pat, &mid);
}

/* A FALLIBLE (`T ! E`) subject's arm (docs/lang/error-model.md). An
 * error-variant struct pattern, or an or of them, mirrors the any-subject
 * arm, reading the cgproto through `.velo__err` (guarded by `.velo__is_err`
 * — an ok value leaves velo__err zeroed, so its NULL obj could never match
 * anyway; the flag test is the semantic statement; lower_eu_err_cond). A
 * capture / wildcard arm matches the OK half (`!velo__is_err`), binding
 * `.velo__ok`; the escape walk's escape_arm_subject_cls relies on it. */
static cx_node_t *
lower_eu_match_arm(cg_t *cg, uint16_t mod, const velo_ast_node_t *arm,
                   unsigned seq_id)
{
    const velo_ast_node_t *pat = arm->a;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (pat->aux == VELO_AST_PAT_CAPTURE || pat->aux == VELO_AST_PAT_WILDCARD) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "if (!velo__match%u.velo__is_err", seq_id));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        if (pat->aux == VELO_AST_PAT_CAPTURE) {
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, lower_match_capture_target(cg, pat));
            cx_push(cg, seq,
                    cx_textf(cg, " = velo__match%u.velo__ok;\n", seq_id));
            cg->indent--;
        }
        if (arm->b != NULL) {
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if ("));
            cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
            cx_push(cg, seq, cx_text(cg, ") {\n"));
            cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            cg->indent--;
        } else {
            cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq, lower_eu_err_cond(cg, mod, pat, seq_id));
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cg->indent++;
    lower_eu_err_binds(cg, mod, seq, pat, seq_id);
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, arm->b)));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n")); /* the tag-test if */
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n")); /* the arm's block */
    return seq;
}

cx_node_t *
lower_opt_match_payload(cg_t *cg, uint16_t mod,
                        const struct velo_lang_type *payload, cg_ctype_t pct,
                        unsigned seq_id)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *pdecl = nominal_decl(payload);
    assert(pct != CT_ENUM || pdecl != NULL);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, pdecl, NULL, payload,
                         (int)pct, NULL));
    cx_push(cg, seq,
            cx_textf(cg, "velo__match%u = velo__mopt%u%s;\n", seq_id, seq_id,
                     payload->nullable ? "" : ".velo__value"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "(void)velo__match%u;\n", seq_id));
    return seq;
}

/* The sync prologue of a match over `T | None` subject @p subj: the optional
 * into `velo__mopt<N>`, then its payload (lower_opt_match_payload). */
static cx_node_t *
lower_opt_match_subject(cg_t *cg, uint16_t mod, const velo_ast_node_t *subj,
                        const struct velo_lang_type *payload, cg_ctype_t pct,
                        unsigned seq_id)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod,
                         nominal_decl(subj->rtype), NULL, subj->rtype,
                         (int)ctype_of(subj), NULL));
    cx_push(cg, seq, cx_textf(cg, "velo__mopt%u = ", seq_id));
    cx_push(cg, seq, lower_native_expr(cg, mod, subj));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, lower_native_head_leave(cg, mod, subj));
    cx_push(cg, seq, lower_opt_match_payload(cg, mod, payload, pct, seq_id));
    return seq;
}

/* One arm over a subject of ctype @p st and type @p subj_t (an optional
 * subject's payload): the per-subject lowerings above. */
static cx_node_t *
lower_match_arm_by_ctype(cg_t *cg, uint16_t mod, cg_ctype_t st,
                         const struct velo_lang_type *subj_t,
                         const velo_ast_node_t *arm, unsigned seq_id)
{
    if (native_match_arm_dead(arm)) {
        return lower_dead_match_arm(cg, mod, arm, seq_id);
    }
    if (cg_match_whole_capture(arm->a, st)) {
        return lower_int_match_arm(cg, mod, arm, seq_id);
    }
    switch (st) {
    case CT_LIST_I64:
        return lower_list_match_arm(cg, mod, arm, seq_id);
    case CT_TUPLE:
        return lower_tuple_match_arm(cg, mod, arm, seq_id);
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
        return lower_dict_match_arm(cg, mod, arm, seq_id, st, subj_t);
    case CT_SUM:
    case CT_PROTOCOL:
        return lower_any_match_arm(cg, mod, arm, seq_id);
    case CT_STRUCT:
        return lower_struct_match_arm(cg, mod, arm, seq_id);
    case CT_ERRUNION:
        return lower_eu_match_arm(cg, mod, arm, seq_id);
    case CT_STRING:
        return lower_str_match_arm(cg, mod, arm, seq_id);
    default:
        return lower_int_match_arm(cg, mod, arm, seq_id);
    }
}

cx_node_t *
opt_presence_cond(cg_t *cg, unsigned seq_id, bool niche, bool present)
{
    return niche ? cx_textf(cg, "velo__mopt%u %s NULL", seq_id,
                            present ? "!=" : "==")
                 : cx_textf(cg, "%svelo__mopt%u.velo__present",
                            present ? "" : "!", seq_id);
}

/* One arm over a `T | None` subject (DEC-OPT-9). The optional is the temp
 * `velo__mopt<N>` and its payload `velo__match<N>`, so an unwrapping arm is
 * the payload's own arm (@p st) behind a presence test; `case None:` tests
 * absence, and `_` / a capture of the whole optional test nothing. */
static cx_node_t *
lower_opt_match_arm(cg_t *cg, uint16_t mod, cg_ctype_t st,
                    const velo_ast_node_t *arm, unsigned seq_id,
                    const struct velo_lang_type *payload)
{
    const velo_ast_node_t *pat = arm->a;
    bool niche = payload != NULL && payload->nullable;
    cx_node_t *seq = cx_seq(cg);
    if (native_match_arm_dead(arm)) {
        return lower_dead_match_arm(cg, mod, arm, seq_id);
    }
    if (velo_ast_pattern_unwraps(pat)) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, opt_presence_cond(cg, seq_id, niche, true));
        cx_push(cg, seq, cx_text(cg, ") {\n"));
        cg->indent++;
        cx_push(cg, seq,
                lower_match_arm_by_ctype(cg, mod, st, payload, arm, seq_id));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (cg_opt_arm_takes_whole(pat) && pat->aux == VELO_AST_PAT_CAPTURE) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_match_capture_target(cg, pat));
        cx_push(cg, seq, cx_textf(cg, " = velo__mopt%u;\n", seq_id));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if ("));
    cx_push(cg, seq,
            velo_ast_pattern_is_none(pat)
                ? opt_presence_cond(cg, seq_id, niche, false)
                : cx_text(cg, "1"));
    if (arm->b != NULL) {
        cx_push(cg, seq, cx_text(cg, " && ("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arm->b));
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, cx_text(cg, ") {\n"));
    cx_push(cg, seq, lower_match_arm_body(cg, mod, arm, seq_id));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* the dead fall-through edge of a TOTAL match, the native twin of
 * the VM compiler's UNREACHABLE (compile_match). Both ask the ONE predicate
 * (velo_ast_match_is_total); the call is a cgrt.h helper needing no `velo__err`
 * in scope, so the three match lowerings (lower_native_match, emit_async_match,
 * emit_gen_match) share this one emission. Called after the last arm and
 * before the `velo__match<N>_end` label. Emits nothing for a non-total match
 * (whose fall-through is real: no arm matched). */
void
emit_match_dead_edge(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *match)
{
    if (!velo_ast_match_is_total(match)) {
        return;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_cgmatch_unreachable();\n"));
}

cx_node_t *
lower_native_match(cg_t *cg, uint16_t mod, const velo_ast_node_t *node)
{
    /* The sequence number is allocated at BUILD time; build order equals
     * serialize order, so numbering matches the streaming emitter. */
    unsigned seq_id = cg->match_seq++;
    cg_ctype_t st = ctype_of(node->a);
    const struct velo_lang_type *opt_payload = NULL;
    bool opt = cg_match_opt_subject(node->a, &opt_payload, &st);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (opt) {
        cx_push(
            cg, seq,
            lower_opt_match_subject(cg, mod, node->a, opt_payload, st, seq_id));
    } else {
        cx_push(cg, seq, cx_indent(cg));
        /* An enum subject temp needs its enum decl for `enum <name>` —
         * nominal_decl (NULL for the non-nominal int/list/dict/any subjects)
         * supplies it. The gate only admits a CT_ENUM subject whose type
         * carries its decl, so a NULL here for an enum is a broken invariant,
         * not a valid input — assert it rather than let emit_enum_cname deref
         * NULL.
         */
        const velo_ast_node_t *subj_decl = nominal_decl(node->a->rtype);
        assert(st != CT_ENUM || subj_decl != NULL);
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, subj_decl, NULL,
                             node->a->rtype, (int)st, NULL));
        cx_push(cg, seq, cx_textf(cg, "velo__match%u = ", seq_id));
        cx_push(cg, seq, lower_native_expr(cg, mod, node->a));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        /* the scrutinee is the statement's HEAD: a fault in it leaves here,
         * so no arm runs on a faulted subject. */
        cx_push(cg, seq, lower_native_head_leave(cg, mod, node->a));
        /* A wildcard-only match never reads the temp (the subject is still
         * evaluated once above for its side effects). */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "(void)velo__match%u;\n", seq_id));
    }
    cg_alloc_save_t alloc_entry;
    cg_alloc_save(cg, &alloc_entry);
    cg_alloc_save_t alloc_acc = {NULL, 0};
    bool have_acc = false;
    for (size_t i = 0; i < node->items.count && !cg->failed; i++) {
        cg_alloc_restore(cg, &alloc_entry);
        cx_push(cg, seq,
                opt ? lower_opt_match_arm(cg, mod, st, node->items.items[i],
                                          seq_id, opt_payload)
                    : lower_match_arm_by_ctype(cg, mod, st, node->a->rtype,
                                               node->items.items[i], seq_id));
        /* Fold this arm's own exit into the running accumulator ONLY when
         * the arm does not itself DIVERT (velo_ast_block_diverts on its
         * body, arm->c) — the exact mirror of typecheck.c's check_stmt MATCH
         * case (`if (!block_diverts(arm->c))`): a diverting arm
         * (return/fail/break/continue) never reaches the match's own join
         * point, so its exit allocation state must not participate in what
         * the LIVE arms agree on, any more than sym_merge folds a diverting
         * arm's symbol snapshot into `acc`. Before this, EVERY arm's exit —
         * diverting or not — was merged unconditionally, so a diverging arm
         * that left a name at a DIFFERENT allocation than its live siblings
         * (or simply never rebound it, leaving it at the pre-match entry
         * allocation) could fall the running merge back to the pre-match
         * entry state via cg_alloc_merge's mismatch fallback — even when
         * every LIVE arm agreed on a rebound type, matching sym_merge's own
         * conclusion that the read is well-typed. That is a confirmed
         * divergence, not a hypothetical one: a 3-arm TOTAL enum match whose
         * middle arm diverts without touching the shadowed name, flanked by
         * two live arms that rebind it identically, emitted `(p)->velo__len`
         * against an `int64_t p` — the checker accepted the post-match read
         * (both live arms agree), and codegen resolved it to the stale
         * pre-match entry variable instead. */
        if (!velo_ast_block_diverts(node->items.items[i]->c,
                                    VELO_AST_FAULT_STAMPED)) {
            if (have_acc) {
                cg_alloc_merge(cg, &alloc_acc, &alloc_entry);
            }
            cg_alloc_save(cg, &alloc_acc);
            have_acc = true;
        }
    }
    /* Mirror typecheck.c's check_stmt MATCH case exactly: if any arm was
     * live, resume from the live-arm fold (a no-op unless the LAST arm
     * processed above diverged, in which case "current" still holds ITS
     * discarded exit state); if every arm diverges, the only live path is
     * "no arm matched" — resume from entry outright. */
    if (have_acc) {
        cg_alloc_restore(cg, &alloc_acc);
        /* Fold in the "no arm matched" entry state ONLY when the match is
         * not already provably TOTAL (velo_ast_match_is_total) — the exact
         * mirror of typecheck.c's check_stmt MATCH case: a total match's entry
         * fall-through is unreachable in the emitted C too (every arm ends in
         * `goto velo__matchN_end` and the last one, if it is an unguarded
         * catch-all, needs no trailing `if` to make that true), so folding it
         * in here would override the live arms' own agreed allocation with a
         * stale one — the confirmed repro was a bare capture arm (a single,
         * trivially-total arm) that shadows an outer local: without this guard,
         * a post-match read resolved to the pre-match (wrong-typed) C variable
         * and emitted uncompilable C, even though every reachable path agrees
         * on the capture's type. */
        if (!velo_ast_match_is_total(node)) {
            cg_alloc_merge(cg, &alloc_entry,
                           &alloc_entry); /* no arm may match */
        }
    } else {
        cg_alloc_restore(cg, &alloc_entry); /* every arm diverges */
    }
    emit_match_dead_edge(cg, seq, node);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "velo__match%u_end:;\n", seq_id));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}
