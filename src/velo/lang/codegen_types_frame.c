/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_types_frame.c
 * @brief C backend, native types: local representation and frame identifiers.
 *
 * The local-declaration representation probes, the rebinding probe, and the
 * per-frame identifier tables (ordinals, spellings, reads, local-ok checks).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h" /* velo_arena_alloc (the frame memo) */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* the joint every minted name is built on */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* True when @p task carries type parameters — a defensive-only
 * predicate (generic originals never reach codegen; task_is_native declines
 * a survivor BY NAME). TOTAL on purpose: a cap term on the tparam count
 * would be a HOLE in the defensive net (a hypothetical
 * 9-tparam original would read as non-generic and slip past the named
 * decline into the concrete path). */
bool
task_is_generic(const velo_ast_node_t *task)
{
    return velo_ast_decl_is_generic(task);
}

bool
local_decl_represents(const struct local_ident *decl,
                      const struct local_ident *later)
{
    /* A capture alongside any OTHER (non-capture) binding of the name is
     * declined — nothing proves the declaration and the pattern's store
     * agree. Two captures get no "always representable"
     * shortcut: rebind_probe_visit types a
     * MATCH_CASE capture from the checker's own stamp on it (the same
     * source match_capture_type/native_local_type's fallback path
     * already read), so they fall through to the ordinary identity
     * comparison below like any other pair of bindings — which is what
     * catches a REAL collision (two captures of one bare name at
     * different real types) instead of silently emitting one
     * type-mismatched C local. A same-typed reuse (by far the common
     * case) still compares equal and is unaffected. */
    if (decl->capture != later->capture) {
        return false;
    }
    /* CT_SUM and CT_PROTOCOL are both spelled `velo_cgproto` — the tagged
     * {tag, obj} representation; emit_native_type has ONE arm for the two, so
     * the tagged declaration absorbs the other tagged kind. It does NOT
     * absorb a struct: a binding's identity is the type the
     * checker stamped the name at, so `mut s: Shape = Circle(3)` then
     * `s = Rect(4, 5)` is a SHAPE binding (it converts at the assignment into
     * this declaration), while an inferred `w = mk()` then `w = Circle(2)` is
     * a CIRCLE binding whose later `w.r` reads a struct pointer -- absorbing
     * it emitted `->r` on the `velo_cgproto`. Nor a scalar: a sum local
     * re-bound at an int is a real collision. */
    if (decl->ct == CT_SUM || decl->ct == CT_PROTOCOL) {
        return later->ct == CT_SUM || later->ct == CT_PROTOCOL;
    }
    /* Strict ctype identity from here — which over-declines the shared
     * spelling: CT_LIST_I64, CT_SET_I64 and CT_SET_STR are all
     * `velo_list_i64 *` (sets reuse the list slot storage), so a
     * list-then-set rebinding is representable but declines. Deliberate
     * conservatism, not a bug: no real program has exercised it, and a
     * decline is safe (it falls to the VM). */
    if (decl->ct != later->ct) {
        return false;
    }
    if (decl->ct == CT_ENUM) {
        return decl->sdecl == later->sdecl;
    }
    if (decl->ct == CT_STRUCT) {
        /* A methodless generic struct is ONE sdecl for every instance, but
         * each instance is its own C struct: the arguments are part of the
         * identity, and a missing type on either side mints a new variable
         * (the safe direction). */
        if (decl->sdecl != later->sdecl) {
            return false;
        }
        if (decl->sdecl == NULL || !struct_decl_is_generic(decl->sdecl)) {
            return true;
        }
        return decl->ltype != NULL && later->ltype != NULL &&
               !struct_insts_differ(decl->ltype, later->ltype);
    }
    if (decl->ct == CT_TUPLE || decl->ct == CT_ERRUNION ||
        decl->ct == CT_FUNC || decl->ct == CT_OPTIONAL) {
        /* Per-shape by-value kinds: ctype identity proves nothing (two tuple
         * shapes, two unions with different ok halves, or two function
         * SIGNATURES share one ctype), so compare the SHAPES. */
        return decl->ltype != NULL && later->ltype != NULL &&
               velo_lang_type_eq(decl->ltype, later->ltype);
    }
    return true;
}

struct rebind_probe {
    const cg_t *cg;
    const char *name; /* the name being probed, for a MATCH_CASE's own
                          find_pattern_capture lookup (a match
                          capture is now typed here too, see below) */
    uint32_t len;
    struct local_ident first;
    bool have_first;
    bool differs;
};

/* Visitor: record the first binding's identity, then flag any later binding
 * that the one declaration cannot represent. A capture is visited as its
 * MATCH_CASE arm (visit_stmt_bindings), which no binding statement can be — so
 * the kind, not a sentinel ctype, is what marks it. */
static bool
rebind_probe_visit(const velo_ast_node_t *b, void *ctx)
{
    struct rebind_probe *p = (struct rebind_probe *)ctx;
    /* A VELO_AST_CASE select capture is a REAL identity, unlike a match
     * capture — persisted and declared at the FUTURE'S ELEMENT type
     * (native_local_type via select_capture_ctype). Type the probe from
     * the arm's own future so two selects reusing one name at DIFFERENT
     * element types collide and decline: the emitter declares one field
     * per name from the FIRST binding, so the second select's read/match
     * emitted non-compiling C (hardcoding {CT_INT} would let a str-vs-int, or a
     * union-vs-int, reuse slip through the gate; the VM keeps running those,
     * an honest decline). */
    struct local_ident id = {CT_INT, NULL, false, NULL};
    if (b->kind == VELO_AST_MATCH_CASE) {
        /* A match capture is typed from the SAME stamp
         * match_capture_type/native_local_type's own fallback path reads
         * (find_pattern_capture's node, typed by the checker): left untyped
         * (CT_INT, capture=true), two captures of the SAME bare name at
         * DIFFERENT real types (e.g. `case v:` under an `int ! ValueError`
         * match, and again under a `Socket ! IoError` one, in one async
         * task) would collapse onto ONE emitted C local and compile into a
         * type-mismatched assignment (`int64_t v = <velo_cgstr *>`). The
         * comparison below can thus tell an actual collision from a
         * harmless same-typed reuse. */
        const velo_ast_node_t *cap =
            b->a != NULL && b->a->kind == VELO_AST_PATTERN
                ? find_pattern_capture(b->a, p->name, p->len)
                : NULL;
        if (cap != NULL && cap->rtype != NULL) {
            const struct velo_lang_type *t = tsubst_resolve(cap->rtype);
            id.ct = ctype_of_type(t);
            id.sdecl = t != NULL ? t->sdecl : NULL;
            id.ltype = t;
        }
        id.capture = true;
    } else if (b->kind == VELO_AST_CASE || b->kind == VELO_AST_RECV_ARM) {
        const struct velo_lang_type *elem = select_case_bound_type(b);
        if (elem != NULL) {
            id.ct = ctype_of_type(elem);
            id.sdecl = elem->sdecl;
            id.ltype = elem;
        }
    } else {
        id.ct = binding_ctype_named(p->cg, b, p->name, p->len, &id.sdecl,
                                    &id.ltype);
    }
    if (!p->have_first) {
        p->first = id;
        p->have_first = true;
        return false;
    }
    if (!local_decl_represents(&p->first, &id)) {
        p->differs = true;
        return true; /* one is enough */
    }
    return false;
}

/* Is @p name bound more than once in @p task, at identities the single C
 * variable cannot all represent? */
static bool
local_rebound_at_other_ctype(const cg_t *cg, const velo_ast_node_t *task,
                             const char *name, uint32_t len)
{
    struct rebind_probe p = {cg,    name, len, {CT_INT, NULL, false, NULL},
                             false, false};
    /* A PARAM is the name's first binding when one matches: the C declaration
     * is the parameter itself (native_local_type checks params first), so the
     * probe is seeded from it — or `task f(n: P)` then `mut n: int = 5` slips
     * through, which is the original hole through the parameter door. */
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *par = task->items.items[i];
        if (par->text_len == len && memcmp(par->text, name, len) == 0) {
            p.first.ct = param_ctype(cg, par);
            p.first.sdecl = param_struct(cg, par);
            p.first.ltype = tsubst_resolve(par->rtype);
            p.have_first = true;
            break;
        }
    }
    (void)visit_block_bindings(task->b, name, len, rebind_probe_visit, &p,
                               true);
    return p.differs;
}

/* ---- the frame's members ---------------------------
 *
 * struct cg_frame_idents's doc (codegen_types_internal.h) is the design: one
 * member per identity class a frame name is ever bound at, resolved per
 * occurrence by that occurrence's own identity. */

/* The identity binding @p b gives @p name: a match-arm CAPTURE's checker stamp,
 * a select CASE capture's future element (select_capture_ctype's rule), else
 * binding_ctype_named (a param is native_local_type's, read by the caller).
 * `capture` stays FALSE: local_decl_represents refuses to let a capture=true
 * identity represent a capture=false one no matter the type -- right for the
 * SYNC gate's own mixed-kind check (rebind_probe_visit sets it), wrong for
 * this member-reuse decision, where a same-typed capture must absorb the
 * base member, mirroring cg_alloc_bind (which hardcodes capture=false on both
 * sides of every comparison). False for a capture the checker did not type
 * (nothing to resolve; native_local_type's fallback covers the base). */
static bool
frame_binding_ident(const cg_t *cg, const velo_ast_node_t *b, const char *name,
                    uint32_t len, struct local_ident *out)
{
    if (b->kind == VELO_AST_MATCH_CASE) {
        const velo_ast_node_t *cap =
            b->a != NULL && b->a->kind == VELO_AST_PATTERN
                ? find_pattern_capture(b->a, name, len)
                : NULL;
        if (cap == NULL || cap->rtype == NULL) {
            return false;
        }
        *out = cg_type_identity(cap->rtype);
        return true;
    }
    *out = (struct local_ident){CT_INT, NULL, false, NULL};
    if (b->kind == VELO_AST_CASE || b->kind == VELO_AST_RECV_ARM) {
        const struct velo_lang_type *elem = select_case_bound_type(b);
        if (elem != NULL) {
            *out = cg_type_identity(elem);
        }
        return true;
    }
    out->ct = binding_ctype_named(cg, b, name, len, &out->sdecl, &out->ltype);
    return true;
}

struct frame_collect_ctx {
    const cg_t *cg;
    const char *name;
    uint32_t len;
    struct cg_frame_idents *out;
};

static bool
frame_idents_visit(const velo_ast_node_t *b, void *ctx)
{
    struct frame_collect_ctx *m = ctx;
    struct local_ident id;
    if (!frame_binding_ident(m->cg, b, m->name, m->len, &id)) {
        return false;
    }
    struct cg_frame_idents *out = m->out;
    if (cg_frame_ordinal(out, &id) != 0) {
        return false; /* an existing member already holds this identity */
    }
    if (out->count == CG_FRAME_MAX_IDENTS) {
        out->overflow = true;
        return true; /* stop; the gate declines the declaration */
    }
    out->idents[out->count++] = id;
    return false; /* keep walking -- more bindings may need members */
}

void
cg_frame_collect_idents(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *decl, const char *name,
                        uint32_t len, struct cg_frame_idents *out)
{
    memset(out, 0, sizeof *out);
    const velo_ast_node_t *sdecl = NULL;
    const struct velo_lang_type *ltype = NULL;
    cg_ctype_t ct = native_local_type(cg, mod, decl, name, len, &sdecl, &ltype);
    out->idents[0] = (struct local_ident){ct, sdecl, false, ltype};
    out->count = 1;
    struct frame_collect_ctx m = {cg, name, len, out};
    (void)visit_block_bindings(decl->b, name, len, frame_idents_visit, &m,
                               /*captures=*/true);
}

int
cg_frame_ordinal(const struct cg_frame_idents *all,
                 const struct local_ident *want)
{
    for (int i = 0; i < all->count; i++) {
        if (local_decl_represents(&all->idents[i], want)) {
            return i + 1;
        }
    }
    return 0;
}

cx_node_t *
cg_frame_member_spelling(cg_t *cg, const char *name, uint32_t len, int ordinal)
{
    if (ordinal <= 1) {
        return cx_ident(cg, name, len);
    }
    return cx_textf(cg, "%.*s" VELO_MANGLE_JOINT_REBIND "%d", (int)len, name,
                    ordinal);
}

/* One memoized answer of cg_frame_idents_of: @p name's members in the frame
 * cg->frame_memo_decl. */
struct cg_frame_memo {
    const char *name; /* cx_intern'd */
    uint32_t len;
    struct cg_frame_idents ids;
};

const struct cg_frame_idents *
cg_frame_idents_of(cg_t *cg, const char *name, uint32_t len)
{
    static const struct cg_frame_idents none = {0};
    assert(cg->frame_decl != NULL);
    if (cg->frame_memo_decl != cg->frame_decl ||
        cg->frame_memo_mod != cg->frame_mod) {
        cg->n_frame_memo = 0; /* another frame's answers: start over */
        cg->frame_memo_decl = cg->frame_decl;
        cg->frame_memo_mod = cg->frame_mod;
    }
    for (int i = 0; i < cg->n_frame_memo; i++) {
        const struct cg_frame_memo *e = &cg->frame_memo[i];
        if (e->len == len && memcmp(e->name, name, len) == 0) {
            return &e->ids;
        }
    }
    if (cg->n_frame_memo == cg->frame_memo_cap) {
        /* Grown into a fresh arena block; the old one stays valid (the
         * arena frees nothing before the compile ends), so a pointer an
         * earlier call returned is never invalidated. */
        int cap = cg->frame_memo_cap == 0 ? 16 : cg->frame_memo_cap * 2;
        struct cg_frame_memo *grown =
            velo_arena_alloc(&cg->cx_arena, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            cg_fail(cg, cg->frame_decl, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory memoizing a frame's members");
            return &none;
        }
        if (cg->n_frame_memo > 0) {
            memcpy(grown, cg->frame_memo,
                   (size_t)cg->n_frame_memo * sizeof *grown);
        }
        cg->frame_memo = grown;
        cg->frame_memo_cap = cap;
    }
    struct cg_frame_memo *e = &cg->frame_memo[cg->n_frame_memo];
    e->name = cx_intern(cg, name, len);
    e->len = len;
    cg_frame_collect_idents(cg, cg->frame_mod, cg->frame_decl, name, len,
                            &e->ids);
    cg->n_frame_memo++;
    return &e->ids;
}

cx_node_t *
cg_frame_spelling(cg_t *cg, const char *name, uint32_t len,
                  const struct local_ident *want)
{
    if (cg->frame_decl == NULL) {
        return cx_ident(cg, name, len);
    }
    const struct cg_frame_idents *all = cg_frame_idents_of(cg, name, len);
    if (all->count <= 1) {
        return cx_ident(cg, name, len);
    }
    int ord = cg_frame_ordinal(all, want);
    if (ord == 0) {
        cg_fail(cg, cg->frame_decl, VELO_CG_UNSUPPORTED,
                "internal: a frame local is written or read at an identity "
                "the frame did not collect (gate/emitter drift)");
        return cx_ident(cg, name, len);
    }
    return cg_frame_member_spelling(cg, name, len, ord);
}

cx_node_t *
cg_frame_bind_spelling(cg_t *cg, const velo_ast_node_t *b, const char *name,
                       uint32_t len)
{
    if (cg->frame_decl == NULL) {
        return cx_ident(cg, name, len);
    }
    int ord = cg_frame_bind_ordinal(cg, cg_frame_idents_of(cg, name, len), b,
                                    name, len);
    if (ord == 0) {
        cg_fail(cg, cg->frame_decl, VELO_CG_UNSUPPORTED,
                "internal: a frame local is bound at an identity the frame "
                "did not collect (gate/emitter drift)");
        return cx_ident(cg, name, len);
    }
    return cg_frame_member_spelling(cg, name, len, ord);
}

int
cg_frame_bind_ordinal(const cg_t *cg, const struct cg_frame_idents *all,
                      const velo_ast_node_t *b, const char *name, uint32_t len)
{
    if (all->count <= 1) {
        return 1;
    }
    struct local_ident id;
    if (!frame_binding_ident(cg, b, name, len, &id)) {
        return 1; /* an untyped capture: native_local_type's base */
    }
    return cg_frame_ordinal(all, &id);
}

cg_ctype_t
cg_frame_bind_type(const cg_t *cg, uint16_t mod, const velo_ast_node_t *decl,
                   const velo_ast_node_t *b, const char *name, uint32_t len,
                   const velo_ast_node_t **sdecl,
                   const struct velo_lang_type **ltype)
{
    if (b != NULL) {
        struct cg_frame_idents all;
        cg_frame_collect_idents(cg, mod, decl, name, len, &all);
        int ord = cg_frame_bind_ordinal(cg, &all, b, name, len);
        if (ord > 1) {
            const struct local_ident *m = &all.idents[ord - 1];
            *sdecl = m->sdecl;
            *ltype = m->ltype;
            return m->ct;
        }
        /* ord 0 (an identity the frame did not collect) is gate/emitter
         * drift: the base answer here, and the spelling site's cg_fail. */
    }
    return native_local_type(cg, mod, decl, name, len, sdecl, ltype);
}

struct local_ident
cg_type_identity(const struct velo_lang_type *t)
{
    const struct velo_lang_type *lt = t != NULL ? tsubst_resolve(t) : NULL;
    return (struct local_ident){ctype_of_type(lt),
                                lt != NULL ? lt->sdecl : NULL, false, lt};
}

struct local_ident
cg_ident_identity(const velo_ast_node_t *ident, struct velo_lang_type *scratch)
{
    if (!velo_ast_read_unwraps(ident)) {
        return cg_type_identity(ident->rtype);
    }
    const struct velo_lang_type *payload = tsubst_resolve(ident->rtype);
    if (payload == NULL) {
        return cg_type_identity(NULL);
    }
    if (payload->kind == VELO_LT_OPTIONAL || payload->nullable) {
        return cg_type_identity(payload); /* defensive: already optional */
    }
    memset(scratch, 0, sizeof *scratch);
    /* the binding's `T | None`: a by-value payload's record, a pointer one
     * the payload marked (type.h `nullable`) */
    if (velo_lang_type_rides_null_niche(payload)) {
        *scratch = *payload;
        scratch->nullable = true;
    } else {
        scratch->kind = VELO_LT_OPTIONAL;
        scratch->elem = payload;
    }
    return cg_type_identity(scratch);
}

typedef struct {
    const char *name;
    uint32_t len;
    const struct cg_frame_idents *all;
    bool ok;
} frame_reads_q_t;

static void
frame_reads_resolve_step(velo_ast_walk_t *w, const velo_ast_node_t *n,
                         uintptr_t tag, void *ctx)
{
    frame_reads_q_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return;
    }
    if (n->kind == VELO_AST_IDENT && n->text_len == q->len &&
        memcmp(n->text, q->name, q->len) == 0) {
        struct velo_lang_type scratch;
        struct local_ident want = cg_ident_identity(n, &scratch);
        if (n->rtype == NULL || cg_frame_ordinal(q->all, &want) == 0) {
            q->ok = false;
            velo_ast_walk_stop(w);
        }
        return;
    }
    if (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
        n->a != NULL && n->a->kind == VELO_AST_IDENT) {
        /* the target of a plain `=` is a binding, not a read */
        velo_ast_walk_push(w, n->b, tag);
        velo_ast_walk_push(w, n->c, tag);
        for (size_t i = 0; i < n->items.count; i++) {
            velo_ast_walk_push(w, n->items.items[i], tag);
        }
        return;
    }
    velo_ast_walk_push_children(w, n, tag);
}

/* Does every READ of @p name under @p n resolve to a collected member? A read
 * is an IDENT of the name -- every one but the target of a plain `=` (a
 * binding, resolved by its own identity); a `+=` target is a read too. An
 * unstamped read resolves to nothing and declines. A LAMBDA's body is its own
 * function (a capture is re-materialized there under the plain name; the
 * capture SITE resolves by the capture plan's type), so it is not walked.
 * A BELT: no corpus read's stamp falls outside its name's collected
 * identities (a sweep compared every multi-allocation SYNC read's stamp with
 * its path-current allocation: 1566 reads, no mismatch). */
static bool
frame_reads_resolve(const velo_ast_node_t *n, const char *name, uint32_t len,
                    const struct cg_frame_idents *all)
{
    frame_reads_q_t q = {name, len, all, true};
    if (n != NULL) {
        (void)velo_ast_walk(n, 0, frame_reads_resolve_step, &q);
    }
    return q.ok;
}

bool
cg_frame_local_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *decl,
                  bool gen, const char *name, uint32_t len)
{
    if (!gen && async_name_is_spawn_future(cg, mod, decl, name, len)) {
        /* A future-bound name's member is always velo_future_t *, and the
         * struct-decl loop (emit_native_async_struct) skips a future name
         * outright rather than ever creating an extra member for it: the
         * OLD full "everything must agree" rule stays for this one name. */
        if (local_rebound_at_other_ctype(cg, decl, name, len)) {
            return CG_DECLINE(decl, "a spawn-future name is rebound at "
                                    "another type (its frame member is "
                                    "always a velo_future_t *)");
        }
        return true;
    }
    struct cg_frame_idents all;
    cg_frame_collect_idents(cg, mod, decl, name, len, &all);
    if (all.overflow) {
        return CG_DECLINE(decl, "a frame local is bound at more distinct "
                                "types than CG_FRAME_MAX_IDENTS members");
    }
    if (all.count <= 1) {
        return true;
    }
    if (!frame_reads_resolve(decl->b, name, len, &all)) {
        return CG_DECLINE(decl, "a read of a retyped frame local carries a "
                                "type none of its bindings has (a belt)");
    }
    return true;
}

struct binding_kinds_probe {
    bool compr; /* a comprehension binding (target or loop var) */
};

static bool
binding_kinds_visit(const velo_ast_node_t *b, void *ctx)
{
    struct binding_kinds_probe *p = (struct binding_kinds_probe *)ctx;
    /* A comprehension binding is the LOOP VAR's (the visitor reports the
     * COMPREHENSION node) — or the TARGET's, when a LET/ASSIGN's rhs is a
     * comprehension (its init interleaves with the iterable, so the
     * allocator cannot guarantee old-value read order). A MATCH_CASE capture
     * is neither shape, so it never sets this — see
     * local_sync_alloc_unsupported's doc for why a capture needs no
     * own classification here. */
    if (b->kind == VELO_AST_COMPREHENSION ||
        ((b->kind == VELO_AST_LET || b->kind == VELO_AST_ASSIGN) &&
         cg_comp_of(b->b, NULL) != NULL)) {
        p->compr = true;
    }
    return false; /* classify every binding */
}

/* The SYNC-path residue the name allocator does not handle, kept declined: an
 * incompatible rebinding THROUGH a comprehension (its target-init interleaves
 * with the iterable, so the old-allocation read order cannot be guaranteed).
 *
 * A match-pattern CAPTURE is not a residue: the capture emitters
 * (lower_match_capture_target) bind through the SAME name-allocation engine a
 * LET/ASSIGN/FOR binding uses, so a capture is exactly as representable as
 * any other binding kind and needs no separate check: cg_alloc_bind mints a
 * fresh ordinal when an existing declaration cannot represent the new identity,
 * whatever binding kind introduced either one. A back-edge-divergent loop
 * rebind needs no clause here either: the CHECKER rejects a top-of-body use of
 * a name whose type diverges across the back-edge (its loop re-check), and
 * every accepted loop shape allocates correctly. Everything but the
 * comprehension residue allocates. */
bool
local_sync_alloc_unsupported(const cg_t *cg, const velo_ast_node_t *task,
                             const char *name, uint32_t len)
{
    struct binding_kinds_probe p = {false};
    (void)visit_block_bindings(task->b, name, len, binding_kinds_visit, &p,
                               true);
    return p.compr && local_rebound_at_other_ctype(cg, task, name, len);
}
