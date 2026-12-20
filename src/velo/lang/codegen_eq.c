/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Per-shape equality/copy machinery and typedef emission for the C backend's
 * three boundary-crossing representations that are not a plain struct: the
 * builtin error-union families (`Socket ! IoError`, `int ! ValueError`, the
 * five `tls` operations, ...; enum builtin_eu_family + the velo_cgeu_*
 * typedef/wrapper emitters), tuples (the velo_cgtup_* token and name here, its
 * typedef, `_eq` and registry in codegen_eq_tuple.c, shared with a same-task
 * fallible position), and a nested container held inside a struct/tuple field
 * (the velo_cgnest_* recursive `_eq`, emitted by codegen_eq_nest.c). Each
 * shape's token/cname naming lives beside its own typedef emitter;
 * program_has_tls / program_has_errunions / program_has_sum_ident_eq answer
 * "does this program need the machinery at all", read once by
 * emit_native_program (codegen.c) to decide which headers/typedefs to emit. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h" /* node_has_fault_view */
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* the joint every minted _eu/_tup/_nest name is built on */
#include "velo/lang/native.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* Does the program use any `tls` bespoke operation?
 *
 * Read for ONE thing: `native_has_fallible`, which is what declares `velo__err`
 * in an emitted run_fn. A parking TLS read can FAULT (a non-positive `max`,
 * sock_read's posture), so a program that only does TLS and never touches a
 * socket or a fallible task still needs the latch -- without it the emitted
 * bad-max guard references an undeclared `velo__err` and the generated C does
 * not compile (reproduced on tls_read_bad_max_faults, out of an `--emit-c` that
 * exited 0). Keyed on the EU families rather than on a fresh walk, so it cannot
 * disagree with the typedefs that same set drives. */
bool
program_has_tls_walk(const cg_t *cg)
{
    for (int fam = EU_FAM_TLS_ACCEPT; fam <= EU_FAM_TLS_WRITE; fam++) {
        if (program_builtin_eu_type(cg, (enum builtin_eu_family)fam) != NULL) {
            return true;
        }
    }
    return false;
}

/* The memoized answer (cg_t.memo_has_tls): asked once per async task and per
 * decl, where a walk per ask would be O(decls x program). */
bool
program_has_tls(const cg_t *cg)
{
    cg_t *m = (cg_t *)cg;
    if (m->memo_has_tls == 0) {
        m->memo_has_tls = program_has_tls_walk(cg) ? 2 : 1;
    }
    return m->memo_has_tls == 2;
}

/* Does @p t hold a union anywhere below a container, a tuple position or a
 * function (a stored result)? A nominal type's members are its own decl's.
 * codegen_program.c's eu_nested_typedefs walks the same positions to the
 * same depth and must stay its twin. */
static bool
type_holds_stored_eu(const struct velo_lang_type *t, int depth)
{
    if (t == NULL || depth > 16 || t->kind == VELO_LT_STRUCT ||
        t->kind == VELO_LT_ENUM || t->kind == VELO_LT_SUM) {
        return false;
    }
    if (t->kind == VELO_LT_ERRUNION) {
        return true;
    }
    if (type_holds_stored_eu(t->elem, depth + 1) ||
        type_holds_stored_eu(t->key, depth + 1)) {
        return true;
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (type_holds_stored_eu(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
stored_eu_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->rtype != NULL && type_holds_stored_eu(n->rtype, 0)) {
        *(bool *)ctx = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
program_has_errunions(const cg_t *cg)
{
    /* A fallible BUILTIN's union exists at CALL sites only — a program can
     * match open()/connect()/int(s) directly with no fallible task
     * anywhere, and it still needs the cgproto + velo_cgeu machinery. */
    for (int fam = 0; fam < EU_FAM_COUNT; fam++) {
        if (program_builtin_eu_type(cg, (enum builtin_eu_family)fam) != NULL) {
            return true;
        }
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL && d->rtype != NULL &&
            d->rtype->kind == VELO_LT_ERRUNION) {
            return true;
        }
        /* a stored result: a List element, a field, a parameter */
        bool stored = false;
        (void)velo_ast_visit(d, stored_eu_visit, &stored);
        if (stored) {
            return true;
        }
        /* An `await h ! TaskFault` binds a union no declaration returns. */
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
            node_has_fault_view(d->b)) {
            return true;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            /* A fallible enum method needs the same
             * error-union plumbing as a fallible struct method's. */
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if ((task_ret_type(md) != NULL &&
                     task_ret_type(md)->kind == VELO_LT_ERRUNION) ||
                    (md->b != NULL && node_has_fault_view(md->b))) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* The SUM_DECL of a STRUCTURAL sum `==`/`!=` (velo_ast_sum_eq_pair over the
 * resolved operand types; a None literal side takes the None arm), or NULL.
 * Read by the gate (sum_eq_lowers), the emitter (lower_binary_sum_eq) and
 * binary_is_same_sum_ident_eq, which it excludes. Exported
 * (codegen_types_internal.h). */
const velo_ast_node_t *
binary_sum_eq_decl(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_BINARY ||
        (n->op != VELO_TOK_EQ && n->op != VELO_TOK_NE) || n->a == NULL ||
        n->b == NULL || n->a->kind == VELO_AST_NONE ||
        n->b->kind == VELO_AST_NONE) {
        return NULL;
    }
    return velo_ast_sum_eq_pair(tsubst_resolve(n->a->rtype),
                                tsubst_resolve(n->b->rtype));
}

/* The ONE same-sum-identity-== predicate (review N3: the gate, the
 * usage scan and the lowering once carried three copies, the loosest at
 * the emitter — the drift shape): a binary ==/!= whose operands are both
 * CT_SUM of one non-NULL sdecl. Exported (codegen_types_internal.h). */
bool
binary_is_same_sum_ident_eq(const velo_ast_node_t *n)
{
    /* Widened from CT_SUM-only to ct_is_cgproto (the follow-up the comment
     * at the gate's == arm always named): a PROTOCOL == is the same
     * {tag, obj} pair compare with the same VM identity semantics as a sum
     * ==. Both operands must be the one nominal decl either way. */
    return n != NULL && n->kind == VELO_AST_BINARY &&
           (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) && n->a != NULL &&
           n->b != NULL && binary_sum_eq_decl(n) == NULL &&
           ct_is_cgproto(ctype_of(n->a)) && ct_is_cgproto(ctype_of(n->b)) &&
           n->a->rtype != NULL && n->b->rtype != NULL &&
           n->a->rtype->sdecl != NULL &&
           n->a->rtype->sdecl == n->b->rtype->sdecl;
}

/* Does @p n contain a SAME-SUM `==`/`!=` — the shape that references the
 * emitted velo_cgproto_ident_eq helper (usage-scanned so an unused
 * static never reaches the generated C, the sock-wrapper precedent)?
 * Differs from the predicate only by the documented NONE exclusion (a
 * sum-None LITERAL compare takes the None arm, not the helper). */
static velo_ast_visit_t
node_has_sum_ident_eq_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (binary_is_same_sum_ident_eq(n) && n->a->kind != VELO_AST_NONE &&
        n->b->kind != VELO_AST_NONE) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_sum_ident_eq(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_sum_ident_eq_visit, NULL);
}

bool
program_has_sum_ident_eq(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (node_has_sum_ident_eq(cg->prog->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* Is @p n a call to the FALLIBLE builtin family named @p nm (open, or the
 * socket pair connect/listen) whose recorded type is the builtin's error
 * union? The unions exist at CALL sites only (no task returns them), so
 * the typedef/wrapper emission cannot find them on a decl. */
bool
call_is_builtin_eu(const velo_ast_node_t *n, const char *nm)
{
    return n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT &&
           n->a->text_len == (uint32_t)strlen(nm) &&
           memcmp(n->a->text, nm, n->a->text_len) == 0 && n->rtype != NULL &&
           n->rtype->kind == VELO_LT_ERRUNION &&
           /* …and NOT a user task of that name. This is the FALLIBLE half of
            * the same selection the plain arms make through call_is_unshadowed,
            * and it needed the guard for the same reason: without it a
            * `task listen(port: int) -> int ! BadPort` had its call site emit
            * velo_cglisten_tcp_eu(…) while velo_user_listen sat defined and
            * never called — uncompilable C. The GATE row was converted and this
            * was not, which is precisely the gate/emitter disagreement the
            * plain arms' rationale warns about.
            *
            * NO `ctype_of(n->a) != CT_FUNC` exclusion here, unlike
            * call_is_unshadowed/chan_call_named/socket_call_named —
            * CHECKED, not assumed: a native function value never has a
            * fallible return. A func-TYPE annotation cannot spell one in
            * the grammar (parse_type's VELO_AST_FUNC_TYPE arm parses its
            * return via a plain recursive parse_type with no
            * parse_errunion_tail call, unlike a task's `-> T ! E`; probed
            * again for `f: (int) -> int ! E`: a parse
            * error), and a FALLIBLE TASK read as a value (`f = half`, whose
            * recorded signature does carry the union) is refused by
            * fn_type_native (fn_pos_native: CT_ERRUNION is not a native
            * position), so no native call through a value has
            * `n->rtype->kind == VELO_LT_ERRUNION` above. Widen
            * fn_pos_native or the function-type grammar to admit a
            * fallible return and this guard would need the same exclusion. */
           /* (the ctor half is defensive: a ctor's rtype is never an
            * ERRUNION, no reachable shape) */
           !call_is_user_decl(n);
}

static bool
node_is_builtin_eu_family(const velo_ast_node_t *n, enum builtin_eu_family fam)
{
    switch (fam) {
    case EU_FAM_OPEN:
        return call_is_builtin_eu(n, "open");
    case EU_FAM_SOCKET:
        return call_is_builtin_eu(n, "connect") ||
               call_is_builtin_eu(n, "listen") ||
               call_is_builtin_eu(n, "listen_shared") ||
               call_is_builtin_eu(n, "subprocess_socket");
    case EU_FAM_INT:
        /* Only the STR-ARG overload carries the union rtype, so this
         * self-selects — int(2.0) never matches. */
        return call_is_builtin_eu(n, "int");
    case EU_FAM_FLOAT:
        return call_is_builtin_eu(n, "float");
    case EU_FAM_SOCK_READ:
        /* Both spellings: `bytes ! IoError` and `str !
         * IoError` are ONE C union (the ctype-keyed name, design §7), so
         * the bytes twin selects the same family and the same wrapper. */
        return call_is_builtin_eu(n, "sock_read") ||
               call_is_builtin_eu(n, "sock_read_bytes");
    case EU_FAM_SOCK_WRITE:
        return call_is_builtin_eu(n, "sock_write") ||
               call_is_builtin_eu(n, "sock_write_bytes");
    case EU_FAM_DECODE:
        /* Keyed on the RECORDED call kind, not the name: decode() is a
         * method rewritten to its free form, and only a RUNTIME receiver's
         * call carries the union rtype (a literal receiver's is a plain
         * str), so this self-selects exactly as EU_FAM_INT does. */
        return call_is(n, VELO_AST_CALL_BUILTIN_DECODE) && n->rtype != NULL &&
               n->rtype->kind == VELO_LT_ERRUNION;
    case EU_FAM_CHARS:
        /* As EU_FAM_DECODE: only a RUNTIME receiver's call carries the
         * union rtype. */
        return call_is(n, VELO_AST_CALL_BUILTIN_CHARS) && n->rtype != NULL &&
               n->rtype->kind == VELO_LT_ERRUNION;
    case EU_FAM_TLS_ACCEPT:
    case EU_FAM_TLS_CONNECT:
    case EU_FAM_TLS_HANDSHAKE:
    case EU_FAM_TLS_READ:
    case EU_FAM_TLS_WRITE:
        /* NOT call_is_builtin_eu: that one excludes a call whose callee is a
         * user TASK, and a `tls` operation's callee IS one -- the `@native`
         * declaration in stdlib/tls.velo. tls_park_kind_of_resolved
         * is the AUTHORITATIVE resolver's cg/mod-LESS twin: this
         * walk has no module id to resolve a declaration with, but the
         * checker's own `resolved_decl` stamp needs none either. A BARE-NAME
         * test would miss a renamed row, and that is NOT benign -- this arm
         * decides whether the row's `velo_cgeu_*_TlsError` typedef is emitted
         * at all, so a program whose only `tls` calls went through a renamed
         * `@native` row compiled `--emit-c` to exit 0 and then failed to
         * compile (`unknown type name 'velo_cgeu_str_TlsError_N'`), never
         * merely gaining an unused extra typedef. */
        return tls_park_kind_of_resolved(n) ==
                   (velo_nat_park_t)(VELO_NAT_PARK_TLS_ACCEPT +
                                     (int)(fam - EU_FAM_TLS_ACCEPT)) &&
               n->rtype != NULL && n->rtype->kind == VELO_LT_ERRUNION;
    case EU_FAM_READ_INTO:
        return velo_ast_call_is_fs_read_into(n) && n->rtype != NULL &&
               n->rtype->kind == VELO_LT_ERRUNION;
    default:
        return false; /* out of range: match nothing, never "float" */
    }
}

struct builtin_eu_find {
    enum builtin_eu_family fam;
    const struct velo_lang_type *found;
};

static velo_ast_visit_t
node_builtin_eu_visit(const velo_ast_node_t *n, void *ctx)
{
    struct builtin_eu_find *f = ctx;
    if (node_is_builtin_eu_family(n, f->fam)) {
        f->found = n->rtype;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The first node of @p n's subtree, in pre-order, of family @p fam. */
static const struct velo_lang_type *
node_builtin_eu_type(const velo_ast_node_t *n, enum builtin_eu_family fam)
{
    struct builtin_eu_find f = {fam, NULL};
    (void)velo_ast_visit(n, node_builtin_eu_visit, &f);
    return f.found;
}

const struct velo_lang_type *
program_builtin_eu_type(const cg_t *cg, enum builtin_eu_family fam)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const struct velo_lang_type *t = node_builtin_eu_type(d, fam);
        if (t != NULL) {
            return t;
        }
    }
    return NULL;
}

/* What an ok half may hold beyond a copy: nothing, a bare Socket, or also a
 * struct whose handles move. */
typedef enum {
    EU_STAYS_IN_TASK, /* crosses nothing, so the error half need not copy */
    EU_MOVES_NOTHING,
    EU_MOVES_SOCKET,
    EU_MOVES_STRUCT_HANDLES
} eu_moves_t;

/* The bytes of resolved error union @p ut's ERROR part in its C name: the
 * error decl's name, plus `_<module id>` for a single error struct. The name
 * is `velo_cgeu_<this length>_<error part>_<ok token>`, so the length fences
 * the error part off from the ok token whatever `_`s either holds (`A_B ! C`
 * and `A ! B_C` name two typedefs), and the ok token, last, needs no fence. */
static size_t
eu_err_part_len(const struct velo_lang_type *ut)
{
    size_t len = ut->sdecl->text_len;
    if (ut->sdecl->kind == VELO_AST_STRUCT_DECL) {
        int d = snprintf(NULL, 0, "_%u", (unsigned)ut->sdecl->mod_id);
        len += d > 0 ? (size_t)d : 0;
    }
    return len;
}

/* The shared body of the eu_cname_buf family (below). */
static bool eu_cname_buf_impl(const cg_t *cg, const struct velo_lang_type *ut,
                              char *buf, size_t cap, eu_moves_t moves);
static bool decl_token_buf(const cg_t *cg, const char *pfx,
                           const velo_ast_node_t *d, char *buf, size_t cap);

/* Render an error union's C type name into @p buf for the async
 * boundary-crossing emitters (the payload struct needs the name as a
 * STRING, not a stream write). Supports the ok halves the await gate admits
 * crossing (int/float/bool/str, plus a boundary-copyable struct, or a
 * tuple whose every position ct_token_buf can token); false for anything else,
 * which the gate declined anyway. The err part mirrors emit_eu_cname: a single
 * error struct's name + module id, or the checker's minted (already-canonical)
 * sum name. */
bool
eu_cname_buf(const cg_t *cg, const struct velo_lang_type *ut, char *buf,
             size_t cap)
{
    return eu_cname_buf_impl(cg, ut, buf, cap, EU_MOVES_NOTHING);
}

/* eu_cname_buf for the two edges that MOVE a handle ok half out of a
 * finishing task (a Socket or a File ok half): a sync-call-to-async result
 * (E4) and a
 * spawn's `await` result (E5) — plus the spawn-site check and the child
 * fulfill / owner await-read emitters that serve exactly those edges. It
 * additionally names a `Socket` ok half (`velo_cgeu_<n>_<E>_socket`, the SAME
 * name emit_eu_cname streams for the in-task union), which crosses by
 * ownership transfer (velo_lang_socket_fulfill_moved /
 * velo_lang_socket_adopt_moved), never a copy. Every OTHER caller —
 * a select capture (E6), a fallible main, a channel element — keeps the
 * plain eu_cname_buf, so a Socket ok half stays declined there: none of
 * those emitters moves a handle. */
bool
eu_cname_buf_moved(const cg_t *cg, const struct velo_lang_type *ut, char *buf,
                   size_t cap)
{
    return eu_cname_buf_impl(cg, ut, buf, cap, EU_MOVES_SOCKET);
}

/* eu_cname_buf for a union that crosses nothing: a fallible main's own result,
 * whose error half need not copy. */
bool
eu_cname_buf_in_task(const cg_t *cg, const struct velo_lang_type *ut, char *buf,
                     size_t cap)
{
    return eu_cname_buf_impl(cg, ut, buf, cap, EU_STAYS_IN_TASK);
}

/* eu_cname_buf_moved for the sync-call edge alone (E4), its child's fulfill and
 * its owner's read: a struct ok half whose handles move
 * (struct_type_moves_handles) is named too. A spawn has no such result. */
bool
eu_cname_buf_sync_moved(const cg_t *cg, const struct velo_lang_type *ut,
                        char *buf, size_t cap)
{
    return eu_cname_buf_impl(cg, ut, buf, cap, EU_MOVES_STRUCT_HANDLES);
}

/* @ref eu_ok_container_copies (codegen_copy_internal.h). */
bool
eu_ok_container_copies(const cg_t *cg, const struct velo_lang_type *ok)
{
    return ok != NULL && container_crosses_boundary_ok(cg, ok) &&
           !container_elem_is_fn(ok) && !container_elem_is_cgproto(ok);
}

static bool
eu_cname_buf_impl(const cg_t *cg, const struct velo_lang_type *ut, char *buf,
                  size_t cap, eu_moves_t moves)
{
    ut = tsubst_resolve(ut);
    if (ut == NULL || ut->kind != VELO_LT_ERRUNION || ut->sdecl == NULL) {
        return false;
    }
    /* The error half is copied, never moved, so a handle in it would die with
     * the child. */
    if (moves != EU_STAYS_IN_TASK && !eu_err_half_copies(cg, ut->sdecl)) {
        return false;
    }
    const struct velo_lang_type *ok = tsubst_resolve(ut->elem);
    /* The ok-half whitelist is the AWAIT GATE's admission (int/float/bool/
     * str/struct — eu_crosses_boundary_ok) and stays explicit: the shared
     * token table can also render an enum, and collapsing onto it without
     * this check would silently widen the gate inside a naming refactor.
     * CT_STRUCT is admitted at the CTYPE level here, same as
     * every other member of the set — whether THIS PARTICULAR struct is
     * actually boundary-copyable (no handle field, no non-copyable
     * container, …) is ct_token_buf's CT_STRUCT arm's job below, since it
     * already has to resolve the struct decl to name it.
     *
     * CT_ARRAY is READER SEVEN of
     * type_crosses_by_aligned_copy, asked here rather than spelled as an
     * inline `== CT_ARRAY`: the predicate is what the crossing emitter
     * (lower_child_future_fulfill's error-union arm) keys its
     * velo_cgarray_copy on, so gate and emitter answer one question.
     *
     * CT_TUPLE is admitted at the CTYPE level here too, same as
     * CT_STRUCT — whether THIS PARTICULAR tuple SHAPE is actually nameable
     * for a crossing (every position one ct_token_buf itself can token; a
     * bare sum/protocol position is not) is ct_token_buf's own CT_TUPLE arm's
     * job right below, the same split CT_STRUCT already documents one
     * struct decl at a time — and whether it is SAFE to deep-copy at all is
     * tuple_crosses_boundary_ok's job right after (velo-reviewer finding: a
     * shape with two or more aliasable positions, e.g. `Tuple[H, G]` where
     * `G`'s own field is the SAME `H` as position 0, would each get an
     * independent copy and diverge from the VM's shared object — a
     * property of the SHAPE, checked here rather than folded into
     * ct_token_buf's per-position walk, which cannot see across
     * positions). */
    cg_ctype_t okct = ctype_of_type(ok);
    char okn[CG_CNAME_BUF_MAX];
    if (eu_ok_is_none(ut)) {
        /* the unit ok half -- nothing to copy, so every
         * crossing admits it (the record crosses by value). */
        int nn = snprintf(okn, sizeof okn, "none");
        if (nn <= 0 || (size_t)nn >= sizeof okn) {
            return false;
        }
    } else if (okct == CT_SOCKET || okct == CT_FILE) {
        /* only on a MOVING edge (eu_cname_buf_moved). The
         * token is emit_ct_token's streamed CT_SOCKET / CT_FILE one,
         * deliberately NOT added to ct_token_buf: that table also names tuple
         * positions and struct fields, which have no move. */
        int sn = snprintf(okn, sizeof okn, "%s",
                          okct == CT_SOCKET ? "socket" : "file");
        if (moves == EU_STAYS_IN_TASK || moves == EU_MOVES_NOTHING || sn <= 0 ||
            (size_t)sn >= sizeof okn) {
            return false;
        }
    } else if (okct == CT_STRUCT && struct_type_moves_handles(cg, ok)) {
        if (moves != EU_MOVES_STRUCT_HANDLES ||
            !struct_inst_token_buf(cg, ok, okn, sizeof okn)) {
            return false;
        }
    } else if (okct == CT_SUM || okct == CT_PROTOCOL) {
        /* A sum/protocol ok half the fulfill re-mints by velo_cgproto_copy:
         * only on the two edges that read a finishing child's result (E4,
         * E5), and only when every struct behind it copies. */
        const velo_ast_node_t *pd =
            okct == CT_SUM ? sum_decl_of_type(ok) : protocol_decl_of_type(ok);
        if ((moves != EU_MOVES_SOCKET && moves != EU_MOVES_STRUCT_HANDLES) ||
            !cgproto_elem_type_crosses_boundary_ok(cg, ok) ||
            !decl_token_buf(cg, "p_", pd, okn, sizeof okn)) {
            return false;
        }
    } else if (cg_cross_classify(okct, ok) == CG_CROSS_CONTAINER) {
        /* A List/Set/Dict ok half the fulfill re-mints by a flat dup or a
         * struct element's __rec (eu_ok_container_copies): only on the two
         * edges that read a finishing child's result (E4, E5). */
        if ((moves != EU_MOVES_SOCKET && moves != EU_MOVES_STRUCT_HANDLES) ||
            !eu_ok_container_copies(cg, ok) ||
            !ct_token_buf(cg, ok, okn, sizeof okn)) {
            return false;
        }
    } else {
        /* CT_OPTIONAL: a by-value record over a scalar, copied as one. */
        if (okct != CT_INT && okct != CT_FLOAT && okct != CT_BOOL &&
            okct != CT_STRING && okct != CT_STRUCT && okct != CT_TUPLE &&
            okct != CT_OPTIONAL && !type_crosses_by_aligned_copy(ok)) {
            return false;
        }
        if (okct == CT_TUPLE && !tuple_crosses_boundary_ok(cg, ok)) {
            return false;
        }
        if (!ct_token_buf(cg, ok, okn, sizeof okn)) {
            return false;
        }
    }
    int n;
    if (ut->sdecl->kind == VELO_AST_STRUCT_DECL) {
        n = snprintf(buf, cap, "velo_cgeu_%zu_%.*s_%u_%s", eu_err_part_len(ut),
                     (int)ut->sdecl->text_len, ut->sdecl->text,
                     (unsigned)ut->sdecl->mod_id, okn);
    } else {
        n = snprintf(buf, cap, "velo_cgeu_%zu_%.*s_%s", eu_err_part_len(ut),
                     (int)ut->sdecl->text_len, ut->sdecl->text, okn);
    }
    return n > 0 && (size_t)n < cap;
}

/* True when two error unions emit the SAME `velo_cgeu_*` typedef — name and
 * body alike, so emitting the second is a C redefinition error rather than a
 * second type. The name is `velo_cgeu_<len>_<errdecl>_<token(ok)>`, so the test
 * is the error DECL plus the ok half's TOKEN; and because the token also
 * decides the typedef's body, name equality is body equality.
 *
 * The token erases whatever the C representation erases (int/char -> `i64`;
 * every slot-storable List -> `list`), which is exactly why velo_lang_type_eq
 * is the WRONG key — see the dedup loop that reads this. The FIVE NOMINAL-OR-
 * STRUCTURAL arms are the exception: an enum's, a struct's, a SUM's and a
 * PROTOCOL's token all carry their own C name, instantiation included (a
 * sum/protocol's through `emit_ct_token`'s injective `p_<Name>` token, LG-S5
 * — `Json ! JsonError` and some other `Shape ! JsonError` share the same OK
 * ctype, CT_SUM, but name two DIFFERENT `p_` tokens), so those compare by
 * TYPE — or two unrelated sums (or protocols) sharing an error struct
 * collapse onto one typedef neither of them wants, same as two
 * instantiations of one generic struct would (the CT_SUM/CT_PROTOCOL admission
 * above: `-> S1 ! Bad` beside `-> S2 ! Bad` would make `--emit-c` exit 0 over C
 * that does not compile, `error: unknown type name
 * 'velo_cgeu_p_..._S2_Bad_0'`). CT_TUPLE joins the set for the identical
 * reason: `ctype_of_type` collapses EVERY heterogeneous-tuple SHAPE onto one
 * ctype, so `Tuple[str, int]` and `Tuple[Header, int]` compare ca == CT_TUPLE
 * == ctype_of_type(kb) and, without this arm, `return true` — two typedefs with
 * completely different bodies (a `velo_cgstr *` first field vs a `struct
 * velo_user_Header *` one) sharing one name. Caught building
 * examples/fallible_tuple.velo: `--emit-c` exited 0, and the SECOND shape's
 * every use site (the task's own return type, its forward declaration, its
 * local) named a typedef that was never emitted — `error: unknown type name
 * 'velo_cgeu_velo_cgtup2_s_velo_user_Header_i64_ParseErr_0'`, uncompilable C,
 * the exact "DECLINE turned into a MISLOWERING" shape the comment above already
 * warns this function's own dedup can produce. velo_lang_type_eq on two
 * VELO_LT_TUPLE types walks positions structurally (the same identity
 * collect_tuple_shape already dedups shapes by), so it is the right comparison
 * here too. */
bool
eu_emits_same_typedef(const cg_t *cg, const struct velo_lang_type *a,
                      const struct velo_lang_type *b)
{
    a = tsubst_resolve(a);
    b = tsubst_resolve(b);
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->sdecl != b->sdecl) {
        return false;
    }
    if (eu_ok_is_none(a) || eu_ok_is_none(b)) {
        /* the unit ok half is its own token (`none`). */
        return eu_ok_is_none(a) && eu_ok_is_none(b);
    }
    const struct velo_lang_type *ka = tsubst_resolve(a->elem);
    const struct velo_lang_type *kb = tsubst_resolve(b->elem);
    cg_ctype_t ca = ctype_of_type(ka);
    if (ca != ctype_of_type(kb)) {
        return false;
    }
    if (ca == CT_TUPLE) {
        /* A tuple ok half's typedef BODY is the tuple's own C name, so two
         * halves emit the same errunion typedef iff they name the same tuple
         * SHAPE — the ctype-keyed name, NOT velo_lang_type_eq, which tells
         * `Tuple[str, int]` from `Tuple[bytes, int]` although both spell
         * `velo_cgtup2_str_i64` (the two emitted one
         * errunion typedef twice, `conflicting types`). Same rule as
         * tuple_shapes_same_cname, one level down. */
        return tuple_shapes_same_cname(cg, ka, kb);
    }
    if (ca == CT_OPTIONAL) {
        /* The record's name decides its body (int and char share one). */
        char na[CG_CNAME_BUF_MAX];
        char nb[CG_CNAME_BUF_MAX];
        return opt_cname_buf(cg, ka, na, sizeof na) &&
               opt_cname_buf(cg, kb, nb, sizeof nb) && strcmp(na, nb) == 0;
    }
    if (ca == CT_ENUM || ca == CT_STRUCT || ca == CT_SUM || ca == CT_PROTOCOL) {
        return velo_lang_type_eq(ka, kb);
    }
    return true;
}

/* The ok half's ctype of a resolved error union (CT_OTHER when not one) —
 * exported for the async TU, where velo_lang_type is opaque. */
cg_ctype_t
eu_ok_ctype(const struct velo_lang_type *ut)
{
    ut = tsubst_resolve(ut);
    if (ut == NULL || ut->kind != VELO_LT_ERRUNION) {
        return CT_OTHER;
    }
    return ctype_of_type(tsubst_resolve(ut->elem));
}

/* The ok half's resolved TYPE of a resolved error union (NULL when not one)
 * — exported for the async TU,
 * where velo_lang_type is opaque and `->elem` cannot be read directly. */
const struct velo_lang_type *
eu_ok_type(const struct velo_lang_type *ut)
{
    ut = tsubst_resolve(ut);
    if (ut == NULL || ut->kind != VELO_LT_ERRUNION) {
        return NULL;
    }
    return tsubst_resolve(ut->elem);
}

/* @ref select_case_bound_type (codegen_types_internal.h). */
const struct velo_lang_type *
select_case_bound_type(const velo_ast_node_t *arm)
{
    if (arm->kind == VELO_AST_RECV_ARM) {
        return tsubst_resolve(arm->rtype); /* the channel's element */
    }
    const struct velo_lang_type *ft =
        arm->a != NULL ? tsubst_resolve(arm->a->rtype) : NULL;
    if (ft == NULL || ft->kind != VELO_LT_FUTURE) {
        return NULL;
    }
    if (arm->c != NULL) {
        return tsubst_resolve(arm->c->rtype);
    }
    return tsubst_resolve(ft->elem);
}

/* @ref fault_view_child_type (codegen_types_internal.h). */
const struct velo_lang_type *
fault_view_child_type(const velo_ast_node_t *aw)
{
    const struct velo_lang_type *ft =
        aw->a != NULL ? tsubst_resolve(aw->a->rtype) : NULL;
    if (ft == NULL || ft->kind != VELO_LT_FUTURE) {
        return NULL;
    }
    return tsubst_resolve(ft->elem);
}

/* @ref fault_view_ok_is_unit (codegen_types_internal.h). */
bool
fault_view_ok_is_unit(const velo_ast_node_t *aw,
                      const struct velo_lang_type *vt)
{
    const struct velo_lang_type *child = fault_view_child_type(aw);
    return child != NULL && vt != NULL && eu_ok_is_none(vt) &&
           ctype_of_type(child) != CT_ERRUNION;
}

/* @ref eu_ok_is_none (codegen_types_internal.h), A `None ! E` union
 * is the ordinary `velo_cgeu_<n>_<E>_none` record whose ok member is a UNIT
 * byte: the record keeps its one shape (every crossing, copy and re-wrap that
 * reads `.velo__is_err` / `.velo__err` is unchanged, and a by-value copy of the
 * union copies the unit along), and nothing ever reads the byte as a value --
 * the checker types a `None ! E` call's ok value as None, which no native
 * position binds. THE READERS, each a place the ok half's VALUE would
 * otherwise be spelled:
 * - ctype_of_type's VELO_LT_ERRUNION arm: the union is CT_ERRUNION at all;
 * - emit_eu_cname / eu_cname_buf_impl: the `none` name token (the crossing
 *   whitelist admits it -- the unit needs no copy);
 * - eu_emits_same_typedef: the typedef dedup keys the `none` token;
 * - emit_eu_ok_member_type (codegen_program.c): the typedef's `uint8_t`;
 * - emit_native_program's main render kind: a `None ! E` main is 'N', as a
 *   None main is (the driver prints None, never the unit byte);
 * - lower_eu_return_value: `return None` / a bare `return` wrap no value;
 * - the sync RETURN emitter (codegen_stmt_lower.c): a bare `return` lowers
 *   as its `return None` twin on a stack copy;
 * - the Domain-escape RETURN arm (codegen_async_branch.c): a bare `return`
 *   stores the ok union explicitly;
 * - native_tryprop_root_ok's two forms (codegen_gate_tryprop.c): a DISCARDED
 * `!` (a bare statement, a `return f() !`) admits it, a BOUND one declines;
 * - the RETURN gate arm (codegen_gate_stmt.c): only a value-less return is
 *   admitted in such a task;
 * NOT a reader, but the same rule: native_eu_pattern_ok declines a capture
 * arm binding the None ok half, asking the PATTERN's recorded type
 * (expr_is_none_typed) -- it has no union type in hand. */
bool
eu_ok_is_none(const struct velo_lang_type *ut)
{
    const struct velo_lang_type *ok = eu_ok_type(ut);
    return ok != NULL && ok->kind == VELO_LT_NONE;
}

/* Can `==` compare tuple position @p pos natively? False for a struct
 * position: C `==` would compare POINTERS, and the checker refuses such an
 * `==` only in a third file. The `_eq` emitter asks it through
 * tuple_shape_eq_ok. Deliberately a WHITELIST: a position kind added later is
 * refused until someone decides how it compares, rather than falling into the
 * emitter's by-value arm by default. */
static bool
tuple_position_eq_ok(const struct velo_lang_type *pos)
{
    switch (ctype_of_type(pos)) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_ENUM:
    case CT_STRING:
    /* A Set position: velo_cgset_eq / velo_cgset_str_eq, the
     * helpers a bare Set `==` calls. */
    case CT_SET_I64:
    case CT_SET_STR:
    /* A by-value `T | None` position: its family's `___I___eq` helper (a
     * str | None one is CT_STRING, compared NULL-safe by the emitter). */
    case CT_OPTIONAL:
        return true;
    /* A nested tuple position: its own shape's `_eq`, emitted before this
     * one (an inner shape's typedef precedes the outer that holds it). */
    case CT_TUPLE:
        return tuple_shape_eq_ok(pos);
    case CT_LIST_I64:
    case CT_DICT_SI:
    case CT_DICT_II: {
        /* A List / Dict position compares through the GLOBAL
         * leaf-element helper a bare `==` of it calls (velo_cglist_str_eq,
         * velo_cgdict_f64_eq, ...; emit_elem_eq_expr's leaf arm). A NESTED
         * container position (`Dict[str, List[int]]`) compares
         * through the minted velo_cgnest_* helper a bare `==` of it calls,
         * which the shape's `_eq` mints itself (emit_nest_eq_once). */
        cg_ctype_t ect = ctype_of_type(tsubst_resolve(pos->elem));
        return ect == CT_INT || ect == CT_FLOAT || ect == CT_BOOL ||
               ect == CT_ENUM || ect == CT_STRING || ect == CT_OPTIONAL ||
               (nest_eq_needed(pos) && container_value_eq_ok(pos));
    }
    default:
        return false;
    }
}

/* whether EVERY position of tuple type @p tt is natively
 * comparable (tuple_position_eq_ok) — the one shape-VALIDITY check asked by
 * three otherwise-independent sites that must never drift apart on which
 * shapes get an `_eq`-family helper: the bare-tuple `==` gate arm
 * (codegen_gate.c), the List/Dict-of-tuples `==` gate arm it shares with
 * (same file), and emit_native_tuple_typedefs's
 * `eq_ok` decision below (which is what actually EMITS `_eq`/`_list_eq`/
 * `_dict_eq`/`_dict_ii_eq` — the gate admits an `==` only where the emitter
 * will have generated the function it calls). False for a non-tuple type or
 * a shape with no positions (ctype_of_type only answers CT_TUPLE for one
 * that has them, so that case is defensive, not reachable). */
bool
tuple_shape_eq_ok(const struct velo_lang_type *tt)
{
    tt = tsubst_resolve(tt);
    if (tt == NULL || tt->elems == NULL || tt->nelems == 0) {
        return false;
    }
    for (uint32_t i = 0; i < tt->nelems; i++) {
        if (!tuple_position_eq_ok(tsubst_resolve(tt->elems[i]))) {
            return false;
        }
    }
    return true;
}

/* @ref container_value_eq_ok (codegen_types_internal.h) for the full contract.
 * Deliberately a WHITELIST, same posture as tuple_position_eq_ok: a VALUE
 * kind added later is refused until someone decides how it recurses, rather
 * than falling into a wrong-by-default arm. */
bool
container_value_eq_ok(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    switch (ctype_of_type(t)) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_ENUM:
    case CT_STRING:
    /* a by-value `T | None`: its family's `___I___eq` and container `_eq`s
     * (codegen_optional.c) */
    case CT_OPTIONAL:
        return true;
    case CT_TUPLE:
        return tuple_shape_eq_ok(t);
    case CT_LIST_I64:
    case CT_DICT_SI:
    case CT_DICT_II:
        /* A List/Dict element recurses into this SAME rule.
         * (A uniform `Tuple[int, int]` is CT_LIST_I64 here too: the checker
         * collapses it onto a plain nested list, per VELO_LT_TUPLE's own
         * elem-vs-elems split read by ctype_of_type, so it needs no
         * separate arm.) */
        return container_value_eq_ok(tsubst_resolve(t->elem));
    default:
        return false;
    }
}

/* Is @p t (a tuple position) a CONTAINER position? The ctype
 * test alone: ctype_of_type admitted the shape only when
 * tuple_container_position_ok held for each such position. */
bool
tup_pos_is_container(const struct velo_lang_type *t)
{
    return container_c_type(ctype_of_type(t)) != NULL;
}

/* The `<pfx><prefix><module><joint><name>` token of declaration @p d into
 * @p buf, False on a missing decl or a name past the buffer (never a
 * truncated token). */
static bool
decl_token_buf(const cg_t *cg, const char *pfx, const velo_ast_node_t *d,
               char *buf, size_t cap)
{
    if (cg == NULL || d == NULL) {
        return false;
    }
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts(cg, d, &mod, &modlen, &name, &namelen);
    int n;
    if (mod != NULL) {
        n = snprintf(buf, cap, "%s%s%.*s%s%.*s", pfx, cg->user_prefix,
                     (int)modlen, mod, VELO_MANGLE_JOINT_MODULE, (int)namelen,
                     name);
    } else {
        n = snprintf(buf, cap, "%s%s%.*s", pfx, cg->user_prefix, (int)namelen,
                     name);
    }
    return n > 0 && (size_t)n < cap;
}

/* The `s_<prefix><module><joint><name>` token of a NON-generic struct @p sd
 * into @p buf: the one spelling ct_token_buf's CT_STRUCT arm and the container
 * namer share, so the two cannot name one struct two ways. */
bool
struct_token_buf(const cg_t *cg, const velo_ast_node_t *sd, char *buf,
                 size_t cap)
{
    return decl_token_buf(cg, "s_", sd, buf, cap);
}

/* @ref struct_inst_token_buf (codegen_types_internal.h). */
bool
struct_inst_token_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
                      size_t cap)
{
    if (!struct_token_buf(cg, nominal_decl(t), buf, cap)) {
        return false;
    }
    size_t used = strlen(buf);
    return struct_suffix_buf(cg, t, buf + used, cap - used);
}

/* The NAME TOKEN of a tuple CONTAINER position into
 * @p buf: `L<n>_<elem>` (List), `S<n>_<elem>` (Set), `D<n>_<key><m>_<value>`
 * (Dict), each inner token LENGTH-PREFIXED so a nominal leaf (an enum's
 * `e_<Name>`, whose name may hold `_`) can never absorb its neighbour. NOT
 * ct_token_buf's one shared `list` token: that table names a C TYPE, and every
 * List is one C type, but a tuple shape's NAME keys its `___I___copy` / `_eq` /
 * render dedup (tuple_shapes_same_cname), and `Tuple[List[int], int]` and
 * `Tuple[List[str], int]` need different `___I___copy` bodies (the str list
 * dups its strings). Injective over C-distinct element shapes: a leaf rides
 * ct_token_buf (i64 / f64 / b / str / e_<Name>), so char / int and bytes /
 * str leaves share a name deliberately -- one C type, one copy, one `==`,
 * and rendering is keyed per descriptor, not per name. False
 * when a part has no token or the buffer is short (the caller declines). */
static bool
tup_container_token_buf(const cg_t *cg, const struct velo_lang_type *t,
                        char *buf, size_t cap)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    char inner[CG_CNAME_BUF_MAX];
    if (tup_pos_is_container(t)) {
        if (!tuple_container_position_ok(t) ||
            !tup_container_token_buf(cg, t->elem, inner, sizeof inner)) {
            return false;
        }
        int n;
        if (t->kind == VELO_LT_DICT) {
            char key[CG_CNAME_BUF_MAX];
            if (!tup_container_token_buf(cg, t->key, key, sizeof key)) {
                return false;
            }
            n = snprintf(buf, cap, "D%zu_%s%zu_%s", strlen(key), key,
                         strlen(inner), inner);
        } else {
            n = snprintf(buf, cap, "%c%zu_%s",
                         t->kind == VELO_LT_SET ? 'S' : 'L', strlen(inner),
                         inner);
        }
        return n > 0 && (size_t)n < cap;
    }
    if (ctype_of_type(t) == CT_STRUCT) {
        /* A struct ELEMENT of a container position: the SAME
         * `s_<module-qualified user name>` spelling ct_token_buf gives a
         * boundary-copyable struct, but without that gate -- an in-task
         * position names a struct that holds a Chan too. The ctype admission
         * (tuple_container_elem_ok) kept the struct non-generic, so the name
         * is the bare user name. */
        return struct_token_buf(cg, nominal_decl(t), buf, cap);
    }
    return ct_token_buf(cg, t, buf, cap);
}

/* The token of tuple position @p pos: a struct by its instantiation (asked
 * for a boundary copy only when @p admit), a sum / protocol `p_<Name>` and a
 * function value `f_<mangle>` (the spellings emit_ct_token's streamed arms
 * write, so a shape's buffered and streamed names agree). */
static bool
tup_pos_token_buf(const cg_t *cg, const struct velo_lang_type *pos, bool admit,
                  char *tok, size_t cap)
{
    switch (ctype_of_type(pos)) {
    case CT_FUNC: {
        int fi = cg != NULL ? fn_sig_index(cg, pos) : -1;
        if (fi < 0) {
            return false;
        }
        int fw = snprintf(tok, cap, "f_%s", cg->fnsigs[fi].mangle);
        return fw > 0 && (size_t)fw < cap;
    }
    case CT_STRUCT:
        return cg != NULL &&
               (!admit || struct_type_crosses_boundary_ok(cg, pos)) &&
               struct_inst_token_buf(cg, pos, tok, cap);
    case CT_SUM:
        return decl_token_buf(cg, "p_", sum_decl_of_type(pos), tok, cap);
    case CT_PROTOCOL:
        return decl_token_buf(cg, "p_", protocol_decl_of_type(pos), tok, cap);
    case CT_TUPLE:
        return admit ? tup_cname_buf(cg, pos, tok, cap)
                     : tup_shape_cname_buf(cg, pos, tok, cap);
    case CT_FILE:
    case CT_SOCKET: {
        /* an in-task shape only: a handle position never crosses. */
        int hw = snprintf(tok, cap, "%s",
                          ctype_of_type(pos) == CT_FILE ? "file" : "socket");
        return !admit && hw > 0 && (size_t)hw < cap;
    }
    default:
        break;
    }
    return tup_pos_is_container(pos)
               ? tup_container_token_buf(cg, pos, tok, cap)
               : ct_token_buf(cg, pos, tok, cap);
}

/* The `velo_cgtup<N>` name of tuple @p tt into @p buf: per position `_<tok>`
 * when the token holds no `_` (i64, str, file, ...), else `_<len>_<tok>`. A
 * token with a `_` embeds a user name, which may end in what reads as the
 * next position's token (`Tuple[A_B, C_i64]` beside
 * `Tuple[A_B_e_velo_user_C, int]`), so its length fences it; a token without
 * one ends at the next `_`. @p any_ctype also names a shape whose ctype is
 * not CT_TUPLE (a uniform tuple), which the streamed emit_tup_cname names. */
static bool
tup_name_core(const cg_t *cg, const struct velo_lang_type *tt, bool admit,
              bool any_ctype, char *buf, size_t cap)
{
    tt = tsubst_resolve(tt);
    if (tt == NULL || tt->kind != VELO_LT_TUPLE || tt->elems == NULL ||
        tt->nelems == 0 || (!any_ctype && ctype_of_type(tt) != CT_TUPLE)) {
        return false;
    }
    int n = snprintf(buf, cap, "velo_cgtup%u", (unsigned)tt->nelems);
    if (n <= 0 || (size_t)n >= cap) {
        return false;
    }
    size_t off = (size_t)n;
    /* no token can outgrow what is left of the name */
    char *tok = malloc(cap - off);
    if (tok == NULL) {
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < tt->nelems && ok; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(tt->elems[i]);
        ok = tup_pos_token_buf(cg, pos, admit, tok, cap - off);
        if (ok) {
            size_t tl = strlen(tok);
            int w = memchr(tok, '_', tl) != NULL
                        ? snprintf(buf + off, cap - off, "_%zu_%s", tl, tok)
                        : snprintf(buf + off, cap - off, "_%s", tok);
            ok = w > 0 && (size_t)w < cap - off;
            off += ok ? (size_t)w : 0;
        }
    }
    free(tok);
    return ok;
}

static bool
tup_cname_ex(const cg_t *cg, const struct velo_lang_type *tt, bool admit,
             char *buf, size_t cap)
{
    return tup_name_core(cg, tt, admit, false, buf, cap);
}

/* Render a heterogeneous tuple SHAPE's C type name (`velo_cgtup<arity>_
 * <tok>_<tok>...`, tup_name_core) into @p buf for the async boundary emitters
 * (the future payload struct needs the name as a STRING, not a stream write) —
 * the buffered twin of emit_tup_cname, on the same shared token table. False
 * when the type is not a CT_TUPLE shape or a token/capacity fails (the
 * gate declines those). */
bool
tup_cname_buf(const cg_t *cg, const struct velo_lang_type *tt, char *buf,
              size_t cap)
{
    return tup_cname_ex(cg, tt, true, buf, cap);
}

/* @ref tup_shape_cname_buf (codegen_types_internal.h). */
bool
tup_shape_cname_buf(const cg_t *cg, const struct velo_lang_type *tt, char *buf,
                    size_t cap)
{
    return tup_cname_ex(cg, tt, false, buf, cap);
}

/* The by-value C type name of an error union:
 * `velo_cgeu_<len>_<err>_<ok>` (eu_err_part_len).
 * Unique per instantiation — the ok part names its type (a struct/enum by
 * its mangled C name), the err part the error decl (a single error struct's
 * name + module id, or the checker's minted `eu___I___…` sum name, one per
 * error set: errunion_sum_decl). */
/* Render the structural NAME TOKEN for a component type of a per-shape
 * by-value typedef into @p buf: the ONE token table every namer shares —
 * streamed (emit_ct_token) and buffered (eu_cname_buf / tup_cname_buf)
 * alike — so velo_cgeu_* and velo_cgtup_* names can never drift apart.
 * Covers the buffer-safe kinds (scalars, str, an enum via the buffered
 * user-name form, and a NON-GENERIC boundary-copyable
 * struct via the same buffered form); a file/socket component, or a
 * GENERIC struct instantiation, only ever appears in a STREAMED name (an
 * eu ok half never admits a File/Socket, and the buffered struct arm below
 * has no bounded suffix machinery), so those arms live in emit_ct_token.
 * False = no token here (the caller decides whether that is a failure). */
bool
ct_token_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
             size_t cap)
{
    int n;
    switch (ctype_of_type(t)) {
    case CT_INT:
        n = snprintf(buf, cap, "i64");
        return n > 0 && (size_t)n < cap;
    case CT_FLOAT:
        n = snprintf(buf, cap, "f64");
        return n > 0 && (size_t)n < cap;
    case CT_BOOL:
        n = snprintf(buf, cap, "b");
        return n > 0 && (size_t)n < cap;
    case CT_STRING:
        n = snprintf(buf, cap, "str");
        return n > 0 && (size_t)n < cap;
    case CT_SHARED:
        n = snprintf(buf, cap, "shd");
        return n > 0 && (size_t)n < cap;
    case CT_SERVED:
        n = snprintf(buf, cap, "svd");
        return n > 0 && (size_t)n < cap;
    case CT_CHAN:
        n = snprintf(buf, cap, "chn");
        return n > 0 && (size_t)n < cap;
    case CT_LIST_I64:
        /* One token for EVERY CT_LIST_I64 shape, deliberately: the ctype
         * erases the element and the container's spelling alike — `List[int]`,
         * `List[str]` and a UNIFORM `Tuple[int, int]` are all
         * `velo_list_i64 *` — so two shapes sharing this token also share
         * their C representation, and the union they name is byte-identical.
         * (`Set[int]` is CT_SET_I64 and takes its own arm below.) A per-element
         * token would mint distinct typedefs for one C type; what it would NOT
         * do is prevent a collision, since `List[int]` and `List[char]` are
         * still one C type — which is why the typedef dedup keys on the NAME
         * (eu_emits_same_typedef) rather than on the token being unique. */
        n = snprintf(buf, cap, "list");
        return n > 0 && (size_t)n < cap;
    /* A Set / Dict ok half: one token per CTYPE, since
     * eu_emits_same_typedef dedups a typedef by the ok half's ctype (two
     * ctypes sharing a token would emit one name twice). Each is one
     * container pointer (container_c_type); the element is erased as in the
     * `list` arm above. */
    case CT_SET_I64:
        n = snprintf(buf, cap, "seti");
        return n > 0 && (size_t)n < cap;
    case CT_SET_STR:
        n = snprintf(buf, cap, "sets");
        return n > 0 && (size_t)n < cap;
    case CT_SET_STRUCT:
        n = snprintf(buf, cap, "setu");
        return n > 0 && (size_t)n < cap;
    case CT_DICT_SI:
        n = snprintf(buf, cap, "dictsi");
        return n > 0 && (size_t)n < cap;
    case CT_DICT_II:
        n = snprintf(buf, cap, "dictii");
        return n > 0 && (size_t)n < cap;
    case CT_DICT_STRUCT:
        n = snprintf(buf, cap, "dictsu");
        return n > 0 && (size_t)n < cap;
    case CT_ENUM: {
        const velo_ast_node_t *ed = nominal_decl(t);
        if (cg == NULL || ed == NULL) {
            return false; /* eu_cname_buf's whitelist never admits CT_ENUM,
                             so a real cg reaches here regardless — belt for
                             a future caller */
        }
        /* Genuinely read-only (user_name_parts is const) and genuinely
         * fallible: a name the buffer cannot hold answers FALSE — no
         * cg_fail from what may be a const gate query, and no truncated
         * (potentially colliding) token ever leaves here. The STREAMED
         * form (emit_ct_token's fallback) stays unbounded, as it always
         * was. */
        const char *mod = NULL;
        const char *name = NULL;
        uint32_t modlen = 0;
        uint32_t namelen = 0;
        user_name_parts(cg, ed, &mod, &modlen, &name, &namelen);
        int n;
        if (mod != NULL) {
            n = snprintf(buf, cap, "e_%s%.*s%s%.*s", cg->user_prefix,
                         (int)modlen, mod, VELO_MANGLE_JOINT_MODULE,
                         (int)namelen, name);
        } else {
            n = snprintf(buf, cap, "e_%s%.*s", cg->user_prefix, (int)namelen,
                         name);
        }
        return n > 0 && (size_t)n < cap;
    }
    case CT_STRUCT: {
        /* A struct OK half crossing a task boundary: named
         * EXACTLY as emit_ct_token's streamed CT_STRUCT arm names the SAME
         * type (`s_` + the struct's module-qualified user name) — the
         * async-boundary typedef and the ordinary in-task `T ! E` typedef
         * (emit_eu_cname -> emit_ct_token) must be the identical C name for
         * the identical type, or the ONE `typedef` neither backend expects
         * to see twice becomes two.
         *
         * A GENERIC struct instantiation is refused here rather than
         * mis-named: this buffered/never-cg_fail namer has no bounded
         * suffix machinery for it (emit_struct_suffix's buffered twin,
         * struct_suffix_str, calls cg_fail on truncation — wrong for a
         * function every caller here uses as a pure boolean GATE test).
         * struct_is_multi is the same "carries a suffix" test
         * struct_suffix_args gates on. Every OK half this bug is about
         * (Request/HttpError, Json, …) is a plain, non-generic struct, so
         * this costs nothing today; a generic OK half stays declined,
         * unchanged from before this widening.
         *
         * struct_decl_crosses_boundary_ok is the SAME predicate a spawn
         * arg / await result is checked against (struct_crosses_boundary_
         * ok) — an `@extern` handle crosses as the raw pointer, anything
         * else must be recursively boundary-copyable (no non-copyable
         * field anywhere in its struct graph). Without this check a
         * struct that merely CONTAINS a non-copyable field (a Socket/File
         * handle, say) would still get a name here and the crossing
         * emitter would walk into a copy fn nothing emits. */
        if (cg == NULL) {
            return false;
        }
        const velo_ast_node_t *sd = nominal_decl(t);
        if (sd == NULL || struct_is_multi(cg, sd) ||
            !struct_type_crosses_boundary_ok(cg, t)) {
            return false;
        }
        return struct_token_buf(cg, sd, buf, cap);
    }
    case CT_ARRAY:
        /* ONE token for EVERY array shape, on exactly the
         * CT_LIST_I64 argument above it: the C representation erases the
         * dtype, the rank and the extents alike — `Array[F32, 4]`,
         * `Array[I32, 9]` and `Tensor[BF16, [2, 3]]` are all
         * `velo_cgarray *` — so two shapes sharing this token share their C
         * type, and the union typedef they name is byte-identical. The dtype
         * is NOT missing from the name by oversight: the descriptor does not
         * carry one (cgarray.h's opening note), the copy takes it as a
         * compile-time argument, and putting it in the typedef name would
         * mint distinct typedefs for one C type. The typedef dedup keys on
         * the NAME (eu_emits_same_typedef), so the collision this would
         * "prevent" is not a collision. */
        n = snprintf(buf, cap, "arr");
        return n > 0 && (size_t)n < cap;
    case CT_TUPLE:
        /* A heterogeneous-tuple ok half: the token IS the
         * tuple's own per-shape structural name (tup_cname_buf, the same
         * `velo_cgtupN_<tok0>_<tok1>...` every other buffered/streamed
         * namer shares) — embedding it whole keeps the eu name injective
         * per SHAPE (two structurally different tuples never collide) with
         * no separate encoding to keep in sync. False (no token) when a
         * position has none: the CROSSING half declines while the SYNC
         * in-task `!` (emit_ct_token's streamed CT_TUPLE fallback, below)
         * still lowers it. */
        return tup_cname_buf(cg, t, buf, cap);
    case CT_OPTIONAL:
        /* A by-value optional: its whole record name, as a tuple's. */
        return opt_cname_buf(cg, t, buf, cap);
    default:
        return false;
    }
}

/* Forward declarations: both are defined much later (their natural home
 * beside the rest of the boundary-copyability machinery), but emit_ct_token's
 * CT_SUM/CT_PROTOCOL arm below needs the decl a sum/protocol TYPE names to
 * mint an injective token — see that arm for why one shared token was wrong.
 */
/* Now declared (non-static) in codegen_copy_internal.h — the region-slot
 * escape gate (codegen_gate_escape.c) shares this resolver for its
 * print/__str__ sum-dispatch arm, the same reason find_struct_by_name is
 * exported. */
/* protocol_decl_of_type is forward-declared far above, with the
 * protocol-dispatch shape test — the first caller in the file. */

/* The streamed form of the token table: the buffered core plus the
 * stream-only components (a struct/file/socket eu ok half, or a same-task
 * tuple position's struct/cgproto). @p msg is the caller's full failure
 * message (cg_fail takes no format args). Returns false (after cg_fail) on a
 * component that has no token. */
static bool
emit_ct_token(cg_t *cg, const struct velo_lang_type *t, const char *msg)
{
    char tok[CG_CNAME_BUF_MAX];
    if (ct_token_buf(cg, t, tok, sizeof tok)) {
        fputs(tok, cg->out);
        return true;
    }
    switch (ctype_of_type(t)) {
    case CT_ENUM:
        /* The buffered core refused (a name past the buffer): stream it
         * unbounded, as this path always did — the cap is a property of the
         * BUFFERED (async-boundary) namers only, not of sync lowering. */
        fputs("e_", cg->out);
        emit_enum_cname(cg, nominal_decl(t));
        return true;
    case CT_STRUCT:
        fputs("s_", cg->out);
        emit_struct_cname(cg, t->sdecl, t);
        return true;
    case CT_FILE:
        fputs("file", cg->out);
        return true;
    case CT_SOCKET:
        fputs("socket", cg->out);
        return true;
    case CT_FUNC: {
        /* A function-value tuple POSITION: one record
         * pointer, named by its signature's registered mangle (`f_<m>`, the
         * `velo_cgclosure_<m>` it points at -- injective per signature, as
         * the typedef is). The buffered twin is tup_pos_token_buf. */
        int fi = fn_sig_index(cg, t);
        if (fi < 0) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED, msg);
            return false;
        }
        fprintf(cg->out, "f_%s", cg->fnsigs[fi].mangle);
        return true;
    }
    case CT_SUM:
    case CT_PROTOCOL: {
        /* LG-S5 review finding: a sum and a protocol share ONE by-value
         * `velo_cgproto {tag, obj}` C REPRESENTATION, but the per-shape tuple
         * TYPEDEF namespace (collect_tuple_shape / emit_tup_cname) dedups a
         * shape by its rendered NAME (tuple_shapes_same_cname), so the token
         * itself must carry the distinction.
         * A single "proto" token here made two STRUCTURALLY DISTINCT tuple
         * shapes (e.g. Tuple[Shape, int] and Tuple[Pet, int], two different
         * sum types at position 0) both name `velo_cgtup2_proto_i64` — two
         * `typedef struct {...} NAME;` for the same NAME is a C "conflicting
         * types" error, not a harmless redefinition, even though the two
         * struct BODIES happen to be byte-identical. So the token must be
         * INJECTIVE per declaration, exactly like the struct/enum arms above
         * (`s_<Name>` / `e_<Name>`) — `p_<Name>` for the sum/protocol decl
         * this TYPE names, module-qualified by emit_user_name the same way. */
        const velo_ast_node_t *pdecl = ctype_of_type(t) == CT_SUM
                                           ? sum_decl_of_type(t)
                                           : protocol_decl_of_type(t);
        if (pdecl == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED, msg);
            return false;
        }
        fputs("p_", cg->out);
        emit_user_name(cg, cg->user_prefix, pdecl);
        return true;
    }
    case CT_TUPLE:
        /* The buffered core (ct_token_buf's own CT_TUPLE arm, above) refused
         * — a POSITION the buffered table cannot token (a bare sum/protocol,
         * the CT_SUM/CT_PROTOCOL admission one level up) or a name past the
         * buffer. Stream it unbounded through emit_tup_cname, which walks
         * this SAME table per position via this same function and so admits
         * whatever a same-task tuple already lowers — the cap is a property
         * of the buffered (async-boundary) namer only, same as the enum/
         * struct arms above. */
        emit_tup_cname(cg, t);
        return !cg->failed;
    default:
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED, msg);
        return false;
    }
}

void
emit_eu_cname(cg_t *cg, const struct velo_lang_type *ut)
{
    ut = tsubst_resolve(ut);
    if (ut == NULL || ut->kind != VELO_LT_ERRUNION || ut->sdecl == NULL) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "an error union could not be named natively (no type)");
        return;
    }
    /* the spelling eu_cname_buf_impl buffers (eu_err_part_len). */
    fprintf(cg->out, "velo_cgeu_%zu_", eu_err_part_len(ut));
    fwrite(ut->sdecl->text, 1, ut->sdecl->text_len, cg->out);
    if (ut->sdecl->kind == VELO_AST_STRUCT_DECL) {
        fprintf(cg->out, "_%u", (unsigned)ut->sdecl->mod_id);
    }
    fputc('_', cg->out);
    if (eu_ok_is_none(ut)) {
        /* the same `none` token eu_cname_buf_impl buffers. */
        fputs("none", cg->out);
    } else {
        (void)emit_ct_token(cg, tsubst_resolve(ut->elem),
                            "an error union's ok half does not lower natively");
    }
}

/* The first size tup_name_alloc tries for a whole tuple name — the nest-eq
 * namer's own buffer (VELO_CG_NEST_NAME_BUF) is sized over this too. */
#define VELO_CG_TUP_NAME_BUF 256
/* The longest name tup_name_alloc renders (its buffer grows 4x from
 * VELO_CG_TUP_NAME_BUF): only the BUFFERED namers cap a shape name. */
#define VELO_CG_TUP_NAME_STREAM_MAX ((size_t)VELO_CG_TUP_NAME_BUF << 12)

/* Tuple @p ut's name (tup_name_core, any ctype) as a malloc'd string the
 * caller frees; NULL when a position has no token or the name passes
 * VELO_CG_TUP_NAME_STREAM_MAX. */
char *
tup_name_alloc(const cg_t *cg, const struct velo_lang_type *ut)
{
    size_t cap = VELO_CG_TUP_NAME_BUF;
    char *name = NULL;
    while (cap <= VELO_CG_TUP_NAME_STREAM_MAX) {
        char *grown = realloc(name, cap);
        if (grown == NULL) {
            break;
        }
        name = grown;
        if (tup_name_core(cg, ut, false, true, name, cap)) {
            return name;
        }
        cap *= 4;
    }
    free(name);
    return NULL;
}

/* The structural C name of a heterogeneous tuple SHAPE (tup_name_core),
 * written out, so a shape's streamed and buffered names are one spelling. The
 * per-program typedef dedup keys on THIS name (tuple_shapes_same_cname), so
 * the registry and every use site agree by construction — two
 * velo_lang_type_eq-distinct shapes that render one name (str/bytes,
 * int/char positions) are one typedef. */
void
emit_tup_cname(cg_t *cg, const struct velo_lang_type *ut)
{
    char *name = tup_name_alloc(cg, ut);
    if (name == NULL) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a tuple could not be named natively");
        return;
    }
    fputs(name, cg->out);
    free(name);
}

/* The answer of a fallible-open wrapper whose File is `velo__f` and whose
 * expected failure is `velo__orc`: the union, its IoError naming
 * @p path (a C expression). */
static void
emit_open_eu_answer(cg_t *cg, const struct velo_lang_type *ut, const char *path)
{
    const velo_ast_node_t *io = ut->sdecl;
    fputs("    if (*velo__err != VELO_SUCCESS) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){0}; /* faulted: the latch stops the caller */\n"
          "    }\n"
          "    if (velo__orc != VELO_SUCCESS) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "            .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, io));
    emit_user_name(cg, "velo_new_", io);
    fprintf(cg->out,
            "(\n                velo__arena, %s, "
            "(int64_t)velo__orc)} };\n"
            "    }\n"
            "    return (",
            path);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__f };\n}\n\n", cg->out);
}

/* The PER-PROGRAM fallible-open wrapper: `velo_cgopen_eu(...)` returns the
 * `File ! IoError` union — cgfile.h cannot (the typedef is per-program).
 * The core shim velo_cg_open reports the open's own failure through the
 * OUT param (the EXPECTED error) while a bad mode / pool exhaustion still
 * faults the latch inside it — on THAT path the wrapper returns a zeroed
 * union rather than an ok half holding a NULL File: the caller's
 * statement guard stops on the latch, but the union's own contract
 * (is_err == 0 implies a live File) must hold for any reader. A program
 * with an `open()` at a FILE PARK SITE also gets velo_cgopen_finish_eu,
 * the same union read off the task's offload slot (velo_cg_open_finish). */
void
emit_open_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut)
{
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgopen_eu(velo_lang_file_pool_t *velo__files, "
          "velo_arena_t *velo__arena,\n"
          "               velo_cgstr *velo__path, velo_cgstr *velo__mode,\n"
          "               int64_t velo__perm, velo_error_code_t *velo__err)\n"
          "{\n"
          "    velo_error_code_t velo__orc = VELO_SUCCESS;\n"
          "    struct velo_lang_file *velo__f = velo_cg_open(\n"
          "        velo__files, velo__arena, velo__path, velo__mode, "
          "velo__perm,\n        velo__err, &velo__orc);\n",
          cg->out);
    emit_open_eu_answer(cg, ut, "velo__path");
    if (!cg_has_open_site(cg)) {
        return;
    }
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgopen_finish_eu(velo_lang_file_pool_t *velo__files, "
          "velo_arena_t *velo__arena,\n"
          "                      void *velo__ctx, velo_error_code_t "
          "*velo__err)\n"
          "{\n"
          "    velo_error_code_t velo__orc = VELO_SUCCESS;\n"
          "    struct velo_lang_file *velo__f = velo_cg_open_finish(\n"
          "        velo__files, velo__ctx, velo__err, &velo__orc);\n",
          cg->out);
    emit_open_eu_answer(cg, ut, "velo_cg_open_path(velo__arena, velo__ctx)");
}

/* The PER-PROGRAM fallible-conversion wrapper (velo_cgint_eu /
 * velo_cgfloat_eu): calls the out-param parse shim (cgobj.h) and wraps a
 * parse failure as a ValueError VALUE {text = the input, code}. Faults
 * cannot originate here (parsing latches nothing); the arena serves the
 * ctor. */
void
emit_conv_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut, bool isint)
{
    const velo_ast_node_t *ve = ut->sdecl;
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "\n%s(velo_arena_t *velo__arena, velo_cgstr *velo__s%s)\n{\n"
            "    velo_error_code_t velo__orc = VELO_SUCCESS;\n"
            "    %s velo__v = %s;\n"
            "    if (velo__orc != VELO_SUCCESS) {\n"
            "        return (",
            isint ? "velo_cgint_eu" : "velo_cgfloat_eu",
            isint ? ", int64_t velo__base" : "", isint ? "int64_t" : "double",
            isint ? "velo_cg_parse_i64(velo__s, velo__base, &velo__orc)"
                  : "velo_cg_parse_f64(velo__s, &velo__orc)");
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "            .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, ve));
    emit_user_name(cg, "velo_new_", ve);
    fputs("(\n                velo__arena, velo__s, "
          "(int64_t)velo__orc)} };\n"
          "    }\n"
          "    return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__v };\n}\n\n", cg->out);
}

/* The PER-PROGRAM decode wrapper (velo_cgdecode_eu): validates the bytes
 * through utf8.h's ONE velo_utf8_validate (the same call the VM's
 * VELO_OP_DECODE_UTF8 and the checker's literal check make) and wraps an
 * ill-formed input as a ValueError VALUE {text: "invalid UTF-8", code: the byte
 * offset of the first ill-formed sequence}; the ok half is the receiver itself
 * (the identity — one representation). Faults cannot originate here; the arena
 * serves the ctor and the text literal. */
void
emit_decode_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut)
{
    const velo_ast_node_t *ve = ut->sdecl;
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgdecode_eu(velo_arena_t *velo__arena, velo_cgstr "
          "*velo__b)\n{\n"
          "    size_t velo__bad = 0;\n"
          "    if (!velo_utf8_validate(velo__b->velo__bytes, "
          "(size_t)velo__b->velo__len,\n"
          "                            &velo__bad)) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "            .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, ve));
    emit_user_name(cg, "velo_new_", ve);
    fputs("(\n                velo__arena, velo_cgstr_lit(velo__arena, "
          "\"invalid UTF-8\", 13),\n"
          "                (int64_t)velo__bad)} };\n"
          "    }\n"
          "    return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__b };\n}\n\n", cg->out);
}

/* The PER-PROGRAM chars wrapper (velo_cgchars_eu): validates the bytes
 * through utf8.h's velo_utf8_validate and wraps an ill-formed input as the
 * ValueError VALUE the VM's CHARS opcode builds {text: the input, code: 0};
 * a well-formed one decodes through velo_cg_chars, which cannot then meet a
 * bad sequence. */
void
emit_chars_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut)
{
    const velo_ast_node_t *ve = ut->sdecl;
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgchars_eu(velo_arena_t *velo__arena, velo_cgstr "
          "*velo__s)\n{\n"
          "    size_t velo__bad = 0;\n"
          "    if (!velo_utf8_validate(velo__s->velo__bytes, "
          "(size_t)velo__s->velo__len,\n"
          "                            &velo__bad)) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "            .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, ve));
    emit_user_name(cg, "velo_new_", ve);
    fputs("(\n                velo__arena, velo__s, (int64_t)0)} };\n"
          "    }\n"
          "    velo_error_code_t velo__vrc = VELO_SUCCESS;\n"
          "    velo_list_i64 *velo__l = velo_cg_chars(velo__arena, velo__s, "
          "&velo__vrc);\n"
          "    return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__l };\n}\n\n", cg->out);
}

/* Which fallible-socket call VARIANTS the program uses —
 * discriminated exactly as the lowering discriminates (listen: int arg =
 * TCP), so an unused variant's wrapper is never
 * emitted (an unused static function would warn under -Wall in the
 * generated C). */
struct sock_eu_uses {
    bool listen_unix, listen_tcp, listen_shared, connect, subprocess_socket;
    bool listen_host, listen_shared_host;
};

typedef struct {
    struct sock_eu_uses *u;
} node_sock_eu_uses_q_t;

static velo_ast_visit_t
node_sock_eu_uses_visit(const velo_ast_node_t *n, void *ctx)
{
    struct sock_eu_uses *u = ((node_sock_eu_uses_q_t *)ctx)->u;
    if (call_is_builtin_eu(n, "listen")) {
        if (n->items.count == 2) {
            u->listen_host = true;
        } else if (ctype_of(n->items.items[0]) == CT_INT) {
            u->listen_tcp = true;
        } else {
            u->listen_unix = true;
        }
    } else if (call_is_builtin_eu(n, "listen_shared")) {
        if (n->items.count == 2) {
            u->listen_shared_host = true;
        } else {
            u->listen_shared = true;
        }
    } else if (call_is_builtin_eu(n, "subprocess_socket")) {
        u->subprocess_socket = true;
    } else if (call_is_builtin_eu(n, "connect")) {
        u->connect = true;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
node_sock_eu_uses(const velo_ast_node_t *n, struct sock_eu_uses *u)
{
    node_sock_eu_uses_q_t q = {u};
    (void)velo_ast_visit(n, node_sock_eu_uses_visit, &q);
}

/* A connect park's end: the finished pending Socket as a `Socket ! IoError`.
 * @p velo__code is its outcome (velo_cg_connect_step); a failed Socket leaves
 * the pool here, carrying the address it tried into the IoError path. */
static void
emit_connect_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut)
{
    const velo_ast_node_t *io = ut->sdecl;
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgconnect_eu(velo_lang_socket_pool_t *velo__pool, "
          "velo_arena_t *velo__arena,\n"
          "                  struct velo_lang_socket *velo__s, "
          "velo_error_code_t velo__code)\n{\n"
          "    if (velo__code == VELO_SUCCESS) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__s };\n"
          "    }\n"
          "    velo_cgstr *velo__path = velo_cg_connect_path(velo__arena, "
          "velo__s);\n"
          "    velo_lang_socket_pool_drop(velo__pool, velo__s);\n"
          "    return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "        .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, io));
    emit_user_name(cg, "velo_new_", io);
    fputs("(\n            velo__arena, velo__path, "
          "(int64_t)velo__code)} };\n}\n\n",
          cg->out);
}

/* The PER-PROGRAM fallible-socket wrappers (the velo_cgopen_eu pattern,
 * one per used variant): each calls the orc out-param core shim
 * (cgsock.h) and wraps the EXPECTED failure as an IoError VALUE whose
 * path field is "the address you tried" — the AF_UNIX path, the TCP
 * host, or the RENDERED port for listen(port) (velo_cgstr_from_i64; the
 * VM renders the same digits, and the parity suite would catch a
 * divergence). Bad arg shapes are checker errors; pool exhaustion / an
 * oversized path still fault inside the shim. */
void
emit_sock_eu_wrappers(cg_t *cg, const struct velo_lang_type *ut)
{
    struct sock_eu_uses u = {false, false, false, false, false, false, false};
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        node_sock_eu_uses(cg->prog->items.items[i], &u);
    }
    const velo_ast_node_t *io = ut->sdecl;
    struct {
        bool used;
        const char *name;
        const char *params;
        const char *shim_call;
        const char *path_expr;
    } vs[6] = {
        {u.listen_unix, "velo_cglisten_unix_eu",
         "velo_cgstr *velo__path, velo_error_code_t *velo__err",
         "velo_cg_listen_unix(velo__pool, velo__path, velo__err, "
         "&velo__orc)",
         "velo__path"},
        {u.listen_tcp, "velo_cglisten_tcp_eu",
         "int64_t velo__port, velo_error_code_t *velo__err",
         "velo_cg_listen_tcp(velo__pool, velo__port, velo__err, &velo__orc)",
         "velo_cgstr_from_i64(velo__arena, velo__port)"},
        {u.listen_shared, "velo_cglisten_shared_eu",
         "int64_t velo__port, velo_error_code_t *velo__err",
         "velo_cg_listen_shared(velo__pool, velo__port, velo__err, "
         "&velo__orc)",
         "velo_cgstr_from_i64(velo__arena, velo__port)"},
        {u.listen_host, "velo_cglisten_host_eu",
         "velo_cgstr *velo__host, int64_t velo__port, "
         "velo_error_code_t *velo__err",
         "velo_cg_listen_host(velo__pool, velo__host, velo__port, false, "
         "velo__err, &velo__orc)",
         "velo__host"},
        {u.listen_shared_host, "velo_cglisten_shared_host_eu",
         "velo_cgstr *velo__host, int64_t velo__port, "
         "velo_error_code_t *velo__err",
         "velo_cg_listen_host(velo__pool, velo__host, velo__port, true, "
         "velo__err, &velo__orc)",
         "velo__host"},
        {u.subprocess_socket, "velo_cgsubprocess_socket_eu",
         "int64_t velo__id, int64_t velo__slot, velo_error_code_t *velo__err",
         "velo_cg_subprocess_socket(velo__pool, velo__id, velo__slot, "
         "velo__err, &velo__orc)",
         "velo_cgstr_from_i64(velo__arena, velo__id)"},
    };
    for (size_t i = 0; i < sizeof vs / sizeof vs[0]; i++) {
        if (!vs[i].used) {
            continue;
        }
        fputs("static ", cg->out);
        emit_eu_cname(cg, ut);
        fprintf(cg->out,
                "\n%s(velo_lang_socket_pool_t *velo__pool, "
                "velo_arena_t *velo__arena,\n"
                "               %s)\n{\n"
                "    velo_error_code_t velo__orc = VELO_SUCCESS;\n"
                "    struct velo_lang_socket *velo__s = %s;\n"
                "    if (*velo__err != VELO_SUCCESS) {\n"
                "        return (",
                vs[i].name, vs[i].params, vs[i].shim_call);
        emit_eu_cname(cg, ut);
        fputs("){0}; /* faulted: the latch stops the caller */\n"
              "    }\n"
              "    if (velo__orc != VELO_SUCCESS) {\n"
              "        return (",
              cg->out);
        emit_eu_cname(cg, ut);
        fprintf(cg->out,
                "){ .velo__is_err = 1,\n"
                "            .velo__err = (velo_cgproto){%d, ",
                struct_index(cg, io));
        emit_user_name(cg, "velo_new_", io);
        fprintf(cg->out,
                "(\n                velo__arena, %s, "
                "(int64_t)velo__orc)} };\n"
                "    }\n"
                "    return (",
                vs[i].path_expr);
        emit_eu_cname(cg, ut);
        fputs("){ .velo__is_err = 0, .velo__ok = velo__s };\n}\n\n", cg->out);
    }
    if (u.connect) {
        emit_connect_eu_wrapper(cg, ut);
    }
}

/* The PER-PROGRAM raw-socket read wrapper: velo_cgsock_read_eu wraps
 * velo_cg_sock_read_raw (cgsock.h -- called only once the emitted async
 * state machine has confirmed the fd readable, exactly like
 * velo_cg_sock_recv) into `str ! IoError`. Unlike connect/listen's
 * address-shaped path field, an already-open socket has no "address
 * attempted" to report, so the wrapper always uses the empty string
 * (velo_cgstr_lit(arena, "", 0)) -- mirrors the VM's vm_sock_ioerror. It is
 * emitted only if the program actually uses it. */
void
emit_sock_read_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut)
{
    const velo_ast_node_t *io = ut->sdecl;
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgsock_read_eu(velo_arena_t *velo__arena,\n"
          "                    struct velo_lang_socket *velo__s, "
          "int64_t velo__max,\n"
          "                    velo_error_code_t *velo__err)\n{\n"
          "    velo_error_code_t velo__orc = VELO_SUCCESS;\n"
          "    velo_cgstr *velo__r = velo_cg_sock_read_raw(\n"
          "        velo__arena, velo__s, velo__max, velo__err, &velo__orc);\n"
          "    if (*velo__err != VELO_SUCCESS) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){0}; /* faulted: the latch stops the caller */\n"
          "    }\n"
          "    if (velo__orc != VELO_SUCCESS) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "            .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, io));
    emit_user_name(cg, "velo_new_", io);
    fputs("(\n                velo__arena, velo_cgstr_lit(velo__arena, \"\", "
          "0), (int64_t)velo__orc)} };\n"
          "    }\n"
          "    return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__r };\n}\n\n", cg->out);
}

/* The PER-PROGRAM `fs.read_into` wrapper: velo_fslang_read_into's answer
 * into `int ! IoError`, a refusal latched as the fault the VM's row raises
 * (`fs.read_into(): <velo_fslang_refusal_text>`), an IoError code the error
 * half with an empty path (as read_at's). Emitted only if the program calls
 * it. */
void
emit_read_into_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut)
{
    const velo_ast_node_t *io = ut->sdecl;
    fputs("static ", cg->out);
    emit_eu_cname(cg, ut);
    fputs("\nvelo_cgread_into_eu(velo_arena_t *velo__arena,\n"
          "                    struct velo_lang_file *velo__f, "
          "int64_t velo__pos,\n"
          "                    velo_cgarray *velo__a, int32_t velo__dt,\n"
          "                    velo_error_code_t *velo__err)\n{\n"
          "    velo_tensor_ref_t velo__r = velo_cgarray_ref(velo__a, "
          "velo__dt);\n"
          "    int64_t velo__n = 0;\n"
          "    int64_t velo__rc =\n"
          "        velo_fslang_read_into(velo__f, velo__pos, &velo__r, "
          "&velo__n);\n"
          "    if (velo__rc < 0) {\n"
          "        if (*velo__err == VELO_SUCCESS) {\n"
          "            *velo__err = velo__rc == VELO_FSLANG_OOM\n"
          "                             ? VELO_ERROR_OUT_OF_MEMORY\n"
          "                             : VELO_ERROR_LANG_RUNTIME;\n"
          "            velo_cgmsgf(\"fs.read_into(): %s\",\n"
          "                        velo_fslang_refusal_text(velo__rc));\n"
          "        }\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){0}; /* faulted: the latch stops the caller */\n"
          "    }\n"
          "    if (velo__rc > 0) {\n"
          "        return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fprintf(cg->out,
            "){ .velo__is_err = 1,\n"
            "            .velo__err = (velo_cgproto){%d, ",
            struct_index(cg, io));
    emit_user_name(cg, "velo_new_", io);
    fputs("(\n                velo__arena, velo_cgstr_lit(velo__arena, \"\", "
          "0), velo__rc)} };\n"
          "    }\n"
          "    return (",
          cg->out);
    emit_eu_cname(cg, ut);
    fputs("){ .velo__is_err = 0, .velo__ok = velo__n };\n}\n\n", cg->out);
}
