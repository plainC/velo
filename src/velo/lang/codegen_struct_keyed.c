/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_struct_keyed.c
 * @brief C backend, struct declarations: keyed set / dict helpers and derived
 * operations.
 *
 * The struct-keyed set and dict helper families (hash, equality and the pool
 * rows they allocate from) and the derived operations (`__str__`, `__eq__`,
 * `__hash__`) emitted per struct.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/cgstruct.h" /* velo_cgstruct_kind_carried (the derived ops) */
#include "velo/lang/codegen_copy_internal.h" /* sum_decl_of_type */
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/type.h"

/* Whether @p n's subtree holds a Set[Struct] VALUE whose element is @p sdecl —
 * so the program needs @p sdecl's per-struct set helpers emitted. */
typedef struct {
    const velo_ast_node_t *sdecl;
} node_uses_struct_set_of_q_t;

static velo_ast_visit_t
node_uses_struct_set_of_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *sdecl = ((node_uses_struct_set_of_q_t *)ctx)->sdecl;
    if (n->rtype != NULL && ctype_of_type(n->rtype) == CT_SET_STRUCT) {
        const struct velo_lang_type *e = tsubst_resolve(n->rtype->elem);
        if (e != NULL && e->sdecl == sdecl) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_uses_struct_set_of(const velo_ast_node_t *n, const velo_ast_node_t *sdecl)
{
    node_uses_struct_set_of_q_t q = {sdecl};
    return velo_ast_visit(n, node_uses_struct_set_of_visit, &q);
}

/* node_uses_struct_set_of's decl_has_feature_ctx trampoline: @p ctx is
 * @p sdecl itself (a plain velo_ast_node_t*, passed through unchanged). */
static bool
node_uses_struct_set_of_ctx(const velo_ast_node_t *n, const void *ctx)
{
    return node_uses_struct_set_of(n, (const velo_ast_node_t *)ctx);
}

/* Whether @p sdecl is used anywhere as a Set element (a Set[<sdecl>] value in
 * any task or method BODY, a task's own PARAMETER default, or a struct/enum
 * FIELD's own default) — the gate for emitting its per-struct set helpers.
 *
 * A body-only scan would miss a Set[<sdecl>] literal that is the
 * feature's ONLY use in the program because it sits in a parameter's or a
 * field's own default expression instead, as with decl_has_channels, but for
 * the struct-set helpers
 * (velo_cgset_<sdecl>___I___new/_add/_contains/_remove) rather than
 * `velo__chans`: the default's own SET LITERAL is constructed at each
 * call/construction site by calling straight into the per-struct helper, so an
 * unreferenced latch would leave that call an implicit (and on a stricter
 * compiler, uncompilable) declaration.
 *
 * decl_has_feature_ctx handles a STRUCT/ENUM decl directly
 * (its own field-default loop, recursing into its own methods) -- ONE call
 * per top-level decl covers the task/field/method cases, so a
 * future latch of this shape has nothing left to hand-derive. */
bool
program_uses_struct_set_of_walk(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if ((d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            decl_has_feature_ctx(d, node_uses_struct_set_of_ctx, sdecl)) {
            return true;
        }
    }
    return false;
}

/* One row of the pool-prefix chain: whether this program threads the pool,
 * its C type and its parameter name. */
typedef struct {
    bool on;
    const char *ty;
    const char *nm;
} pool_row_t;
enum { POOL_ROWS = 3 };

/* THE ONE pool-prefix table (files -> chans -> sockets), read by
 * pool_prefix_strings and pool_prefix_ctx_strings: the keyed trampolines'
 * ctx struct is filled POSITIONALLY from pool_prefix_strings' xargs, so the
 * two must walk the same rows in the same order. */
static void
pool_rows(const cg_t *cg, pool_row_t row[POOL_ROWS])
{
    row[0] = (pool_row_t){cg->native_has_files, "velo_lang_file_pool_t *",
                          "velo__files"};
    row[1] = (pool_row_t){cg->native_has_channels, "velo_chan_pool_t *",
                          "velo__chans"};
    row[2] = (pool_row_t){cg->native_has_sockets, "velo_lang_socket_pool_t *",
                          "velo__sockets"};
}

/* The pool prefix between arena and err, in lower_native_signature's exact
 * chain (files → chans → sockets) — a dunder is an ORDINARY method call
 * after the checker's rewrite, so its real signature threads the pool
 * family, and the struct-set/dict helpers' forward decls, own signatures,
 * and internal __eq__ calls must all match (the hardcoded (arena, err)
 * shape was the review's conflicting-types break, latent at HEAD for a
 * files-latched Set[Struct]). Three spellings of the one chain: decl-only
 * types, named params, call args — each with a trailing ", " so they splice
 * between arena's and err's. */
void
pool_prefix_strings(const cg_t *cg, char *xtypes, size_t tcap, char *xparams,
                    size_t pcap, char *xargs, size_t acap)
{
    xtypes[0] = '\0';
    xparams[0] = '\0';
    xargs[0] = '\0';
    pool_row_t row[POOL_ROWS];
    pool_rows(cg, row);
    for (size_t i = 0; i < POOL_ROWS; i++) {
        if (!row[i].on) {
            continue;
        }
        size_t tl = strlen(xtypes);
        size_t pl = strlen(xparams);
        size_t al = strlen(xargs);
        (void)snprintf(xtypes + tl, tcap - tl, "%s, ", row[i].ty);
        (void)snprintf(xparams + pl, pcap - pl, "%s%s, ", row[i].ty, row[i].nm);
        (void)snprintf(xargs + al, acap - al, "%s, ", row[i].nm);
    }
}

/* The pool-prefix chain (pool_prefix_strings') as the members of a keyed
 * trampoline's context struct (@p xfields: "velo_lang_file_pool_t
 * *velo__files; ", ...) and as the trampoline's reads of them (@p xctx:
 * "velo__x->velo__files, ", ...) -- the same rows in the same order, so
 * a positional initialiser built from pool_prefix_strings' xargs fills the
 * struct exactly. */
static void
pool_prefix_ctx_strings(const cg_t *cg, char *xfields, size_t fcap, char *xctx,
                        size_t ccap)
{
    xfields[0] = '\0';
    xctx[0] = '\0';
    pool_row_t row[POOL_ROWS];
    pool_rows(cg, row);
    for (size_t i = 0; i < POOL_ROWS; i++) {
        if (!row[i].on) {
            continue;
        }
        size_t fl = strlen(xfields);
        size_t cl = strlen(xctx);
        (void)snprintf(xfields + fl, fcap - fl, "%s%s; ", row[i].ty, row[i].nm);
        (void)snprintf(xctx + cl, ccap - cl, "velo__x->%s, ", row[i].nm);
    }
}

/* Does struct @p sdecl's `__eq__` take a sum / protocol `other`?
 * Then its C signature (lower_native_signature) carries a `velo_cgproto`
 * cell, not a `struct S *`, and the keyed-ops forward declaration and
 * trampoline must spell and pass it the same way: the query struct is minted
 * into `{struct_index, pointer}`, exactly the widening lower_native_expr_to
 * gives a struct argument bound to a sum / protocol parameter. Read by
 * emit_native_struct_keyed_ops at both of its sites (the prototype and the
 * `_eq` trampoline) and by emit_native_struct_derived_ops's field-eq
 * trampoline (`velo_cgsops_<S>_eq`). */
static bool
eq_other_is_cgproto(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *eq = method_of(sdecl, "__eq__", 6);
    return eq != NULL && eq->items.count >= 2 &&
           ct_is_cgproto(param_ctype(cg, eq->items.items[1]));
}

/* The keyed-ops trampolines for a struct used as a Set element or Dict key:
 * `velo_cgkops_<S>_ctx` carries the executor's pool prefix
 * (arena, pools, err), and `velo_cgkops_<S>_hash` / `_eq` adapt the struct's
 * generated `__hash__` / `__eq__` -- hand-written or `@derive`d alike
 * -- to velo_cgkeyed_ops' `(ctx, slot, ...)` shape, reporting a
 * dunder fault (latched in the ctx's err) as false. The per-struct set and
 * dict helpers below build their ops record from these and call the shared
 * probe (velo/lang/cgkeyed.h via cgobj.h's velo_cgkeyed_set_* /
 * velo_cgkeyed_dict_*), so the two backends run ONE probe and the count rule
 * holds by construction. Emitted once per struct, before either
 * helper family. */
void
emit_native_struct_keyed_ops(cg_t *cg, const velo_ast_node_t *sdecl)
{
    char sn[CG_CNAME_BUF_MAX];
    user_name_str(sn, sizeof sn, cg, cg->user_prefix, sdecl);
    const char *sfx = user_name_bare(cg, sn);
    char eqfn[160];
    member_cname_str(eqfn, sizeof eqfn, cg, cg->user_prefix, sdecl, "__eq__");
    char hashfn[160];
    member_cname_str(hashfn, sizeof hashfn, cg, cg->user_prefix, sdecl,
                     "__hash__");
    char xtypes[160];
    char xparams[224];
    char xargs[96];
    pool_prefix_strings(cg, xtypes, sizeof xtypes, xparams, sizeof xparams,
                        xargs, sizeof xargs);
    char xfields[224];
    char xctx[160];
    pool_prefix_ctx_strings(cg, xfields, sizeof xfields, xctx, sizeof xctx);
    /* a protocol / sum `other` is the two-slot cell. */
    bool proto_other = eq_other_is_cgproto(cg, sdecl);
    char otype[160];
    char oarg[224];
    if (proto_other) {
        (void)snprintf(otype, sizeof otype, "velo_cgproto");
        (void)snprintf(oarg, sizeof oarg,
                       "(velo_cgproto){%d, (void *)(uintptr_t)velo__query}",
                       (int)struct_index(cg, sdecl));
    } else {
        (void)snprintf(otype, sizeof otype, "struct %s *", sn);
        (void)snprintf(oarg, sizeof oarg, "(struct %s *)(uintptr_t)velo__query",
                       sn);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg,
                     "/* %s keyed BY VALUE (Set[%s] / Dict[%s, V]): the shared "
                     "probe in velo/lang/cgkeyed.h over %s/%s. "
                     "*/\n"
                     "bool %s(velo_arena_t *, %svelo_error_code_t *, struct %s "
                     "*, %s);\n"
                     "int64_t %s(velo_arena_t *, %svelo_error_code_t *, "
                     "struct %s *);\n"
                     "typedef struct velo_cgkops_%s_ctx {\n"
                     "    velo_arena_t *velo__arena;\n"
                     "    %svelo_error_code_t *velo__err;\n"
                     "} velo_cgkops_%s_ctx;\n",
                     sfx, sfx, sfx, hashfn, eqfn, eqfn, xtypes, sn, otype,
                     hashfn, xtypes, sn, sfx, xfields, sfx));
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline bool velo_cgkops_%s_hash(void *velo__c, "
                     "int64_t velo__slot, int64_t *velo__out) {\n"
                     "    velo_cgkops_%s_ctx *velo__x = (velo_cgkops_%s_ctx "
                     "*)velo__c;\n"
                     "    *velo__out = velo_cgkeyed_struct_hash(%s("
                     "velo__x->velo__arena, %svelo__x->velo__err, "
                     "(struct %s *)(uintptr_t)velo__slot));\n"
                     "    return *velo__x->velo__err == VELO_SUCCESS;\n"
                     "}\n"
                     "static inline bool velo_cgkops_%s_eq(void *velo__c, "
                     "int64_t velo__stored, int64_t velo__query, bool "
                     "*velo__out) {\n"
                     "    velo_cgkops_%s_ctx *velo__x = (velo_cgkops_%s_ctx "
                     "*)velo__c;\n"
                     "    *velo__out = %s(velo__x->velo__arena, "
                     "%svelo__x->velo__err, (struct %s *)(uintptr_t)"
                     "velo__stored, %s);\n"
                     "    return *velo__x->velo__err == VELO_SUCCESS;\n"
                     "}\n\n",
                     sfx, sfx, sfx, hashfn, xctx, sn,       /* hash */
                     sfx, sfx, sfx, eqfn, xctx, sn, oarg)); /* eq */
    cx_write(cg, seq);
}

/* The two statements every per-struct keyed helper opens with: the ctx over
 * its own pool-prefix parameters (@p xargs, pool_prefix_strings' spelling)
 * and the ops record over the struct's trampolines. */
static cx_node_t *
keyed_ops_open(cg_t *cg, const char *sfx, const char *xargs)
{
    return cx_textf(cg,
                    "    velo_cgkops_%s_ctx velo__c = {velo__arena, "
                    "%svelo__err};\n"
                    "    velo_cgkeyed_ops velo__o = {velo_cgkops_%s_hash, "
                    "velo_cgkops_%s_eq, &velo__c};\n",
                    sfx, xargs, sfx, sfx);
}

/* Emit the per-struct Set[<S>] helpers — a value-deduping set over the
 * velo_list_i64 keyed body (struct pointers cast into the int64 slots, like
 * List[<S>], plus the cached-hash and index columns), each a thin wrapper
 * that builds the ops record (emit_native_struct_keyed_ops) and calls the
 * shared probe through cgobj.h's velo_cgkeyed_set_*. The count rule is the
 * VM's because the probe IS the VM's: `__hash__` EXACTLY
 * ONCE per add / contains / remove, on the query; `__eq__` only against a
 * stored element with an EQUAL cached hash, in insertion order, first match,
 * as `stored.__eq__(query)`; the crossing copy carries the hashes
 * (emit_native_container_copy_one). A remove MISS latches
 * VELO_LANG_FAULT_SET_REMOVE_MISSING, as the VM's remove() faults. Each
 * helper's parameter ORDER matches its emission site: contains/remove take
 * (s, v, arena, pools, err) like the `in`/remove sites; add/new take (arena,
 * pools, err, …) like the add/literal sites. `static inline`; an unused one
 * is covered by the parity flags' demotion or a unit's helper GC. */
void
emit_native_struct_set_helpers(cg_t *cg, const velo_ast_node_t *sdecl)
{
    char sn[CG_CNAME_BUF_MAX]; /* the struct's C name, `velo_user_<S>` */
    user_name_str(sn, sizeof sn, cg, cg->user_prefix, sdecl);
    const char *sfx = user_name_bare(cg, sn); /* the helper infix */
    char xtypes[160];
    char xparams[224];
    char xargs[96];
    pool_prefix_strings(cg, xtypes, sizeof xtypes, xparams, sizeof xparams,
                        xargs, sizeof xargs);
    cx_node_t *seq = cx_seq(cg);
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline bool velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL
                 "contains(velo_list_i64 "
                 "*velo__s, struct %s *velo__v, velo_arena_t "
                 "*velo__arena, %svelo_error_code_t *velo__err) {\n",
                 sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgkeyed_set_contains(velo__s, "
                        "(int64_t)(uintptr_t)velo__v, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline void velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL
                 "add(velo_arena_t "
                 "*velo__arena, %svelo_error_code_t *velo__err, "
                 "velo_list_i64 *velo__s, struct %s *velo__v) {\n",
                 sfx, xparams, sn));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgkeyed_set_add(velo__arena, velo__s, "
                        "(int64_t)(uintptr_t)velo__v, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline velo_list_i64 "
                     "*velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL "new("
                     "velo_arena_t *velo__arena, %svelo_error_code_t "
                     "*velo__err, struct %s **velo__src, int64_t velo__n) {\n"
                     "    velo_list_i64 *velo__s = "
                     "velo_cglist_i64_new(velo__arena, (const int64_t *)0, "
                     "0);\n"
                     "    for (int64_t velo__k = 0; velo__k < velo__n; "
                     "velo__k++)\n"
                     "        velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL
                     "add(velo__arena, %svelo__err, "
                     "velo__s, velo__src[velo__k]);\n"
                     "    return velo__s;\n"
                     "}\n",
                     sfx, xparams, sn, sfx, xargs));
    /* `set(xs)`: the list's slots (struct pointers) added in
     * order, so the value-duplicates collapse to the first occurrence. */
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline velo_list_i64 "
                     "*velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL "from_list("
                     "velo_arena_t *velo__arena, %svelo_error_code_t "
                     "*velo__err, const velo_list_i64 *velo__src) {\n"
                     "    velo_list_i64 *velo__s = "
                     "velo_cglist_i64_new(velo__arena, (const int64_t *)0, "
                     "0);\n"
                     "    if (velo__src == NULL)\n"
                     "        return velo__s;\n"
                     "    for (int64_t velo__k = 0; velo__k < "
                     "velo__src->velo__len; velo__k++)\n"
                     "        velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL
                     "add(velo__arena, %svelo__err, "
                     "velo__s, (struct %s *)(uintptr_t)"
                     "velo__src->velo__items[velo__k]);\n"
                     "    return velo__s;\n"
                     "}\n",
                     sfx, xparams, sfx, xargs, sn));
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline bool velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL
                 "remove(velo_list_i64 "
                 "*velo__s, struct %s *velo__v, velo_arena_t "
                 "*velo__arena, %svelo_error_code_t *velo__err) {\n",
                 sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgkeyed_set_remove(velo__s, "
                        "(int64_t)(uintptr_t)velo__v, &velo__o, "
                        "velo__err);\n}\n"));
    /* discard: remove without the miss fault. */
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline void velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL
                 "discard(velo_list_i64 "
                 "*velo__s, struct %s *velo__v, velo_arena_t "
                 "*velo__arena, %svelo_error_code_t *velo__err) {\n",
                 sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgkeyed_set_discard(velo__s, "
                        "(int64_t)(uintptr_t)velo__v, &velo__o, "
                        "velo__err);\n}\n"));
    /* The Set algebra (cgobj.h's velo_cgset_bulk / _is) with this struct's
     * keyed ops; (arena, pools, err, ...) like add. */
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline velo_list_i64 "
                     "*velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL "bulk("
                     "velo_arena_t *velo__arena, %svelo_error_code_t "
                     "*velo__err, velo_cgkeyed_bulk_form velo__form, int "
                     "velo__op, velo_list_i64 *velo__a, const velo_list_i64 "
                     "*velo__b, bool velo__b_list) {\n",
                     sfx, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgset_bulk(velo__arena, velo__form, "
                        "velo__op, velo__a, velo__b, velo__b_list, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline bool "
                     "velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL "bulk_is("
                     "velo_arena_t *velo__arena, %svelo_error_code_t "
                     "*velo__err, int velo__op, velo_list_i64 *velo__a, "
                     "const velo_list_i64 *velo__b, bool velo__b_list) {\n",
                     sfx, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgset_bulk_is(velo__arena, velo__op, "
                        "velo__a, velo__b, velo__b_list, &velo__o, "
                        "velo__err);\n}\n\n"));
    cx_write(cg, seq);
}

/* Whether @p n's subtree holds a Dict[Struct, V] VALUE whose KEY is @p sdecl —
 * so the program needs @p sdecl's per-struct dict helpers emitted. The set
 * scan's key-side twin. */
typedef struct {
    const velo_ast_node_t *sdecl;
} node_uses_struct_dict_of_q_t;

static velo_ast_visit_t
node_uses_struct_dict_of_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *sdecl = ((node_uses_struct_dict_of_q_t *)ctx)->sdecl;
    if (n->rtype != NULL && ctype_of_type(n->rtype) == CT_DICT_STRUCT) {
        const struct velo_lang_type *k = tsubst_resolve(n->rtype->key);
        if (k != NULL && k->sdecl == sdecl) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_uses_struct_dict_of(const velo_ast_node_t *n, const velo_ast_node_t *sdecl)
{
    node_uses_struct_dict_of_q_t q = {sdecl};
    return velo_ast_visit(n, node_uses_struct_dict_of_visit, &q);
}

/* node_uses_struct_dict_of's decl_has_feature_ctx trampoline (the set scan's
 * key-side twin above). */
static bool
node_uses_struct_dict_of_ctx(const velo_ast_node_t *n, const void *ctx)
{
    return node_uses_struct_dict_of(n, (const velo_ast_node_t *)ctx);
}

/* Whether @p sdecl is used anywhere as a dict KEY (a Dict[<sdecl>, V] value
 * in any task or method BODY, a task's own PARAMETER default, or a
 * struct/enum FIELD's own default) — the gate for emitting its per-struct
 * dict helpers. The set scan's key-side twin above, with the
 * SAME under-scan hazard (a Dict[<sdecl>, V] literal whose only occurrence in
 * the program is a default would be a call into
 * velo_cgdict_<sdecl>___I___new with no definition emitted). The scan goes
 * through decl_has_feature_ctx's own STRUCT/ENUM handling, same as
 * program_uses_struct_set_of just above -- see its doc for
 * the full reasoning. */
bool
program_uses_struct_dict_of_walk(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if ((d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            decl_has_feature_ctx(d, node_uses_struct_dict_of_ctx, sdecl)) {
            return true;
        }
    }
    return false;
}

/* One struct a Set[Struct] holds as its element / a Dict[Struct, V] has as its
 * key. */
struct cg_sdecl_hit {
    const velo_ast_node_t *sdecl;
    struct cg_sdecl_hit *next;
};

struct keyed_collect {
    cg_t *cg;
    bool oom;
};

static bool
keyed_hit_add(struct keyed_collect *c, struct cg_sdecl_hit **head,
              const velo_ast_node_t *sdecl)
{
    for (const struct cg_sdecl_hit *o = *head; o != NULL; o = o->next) {
        if (o->sdecl == sdecl) {
            return true;
        }
    }
    struct cg_sdecl_hit *h = velo_arena_alloc(&c->cg->cx_arena, sizeof *h);
    if (h == NULL) {
        c->oom = true;
        return false;
    }
    h->sdecl = sdecl;
    h->next = *head;
    *head = h;
    return true;
}

/* The two scans' visitors in one pass: same tests as
 * node_uses_struct_set_of_visit / node_uses_struct_dict_of_visit, recording
 * instead of stopping. */
static velo_ast_visit_t
keyed_collect_visit(const velo_ast_node_t *n, void *ctx)
{
    struct keyed_collect *c = ctx;
    if (n->rtype == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    cg_ctype_t ct = ctype_of_type(n->rtype);
    if (ct == CT_SET_STRUCT) {
        const struct velo_lang_type *e = tsubst_resolve(n->rtype->elem);
        if (e != NULL && e->sdecl != NULL &&
            !keyed_hit_add(c, &c->cg->memo_set_elems, e->sdecl)) {
            return VELO_AST_VISIT_STOP;
        }
    } else if (ct == CT_DICT_STRUCT) {
        const struct velo_lang_type *k = tsubst_resolve(n->rtype->key);
        if (k != NULL && k->sdecl != NULL &&
            !keyed_hit_add(c, &c->cg->memo_dict_keys, k->sdecl)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
keyed_collect_node(const velo_ast_node_t *n, const void *ctx)
{
    (void)velo_ast_visit(n, keyed_collect_visit, (void *)ctx);
    return ((const struct keyed_collect *)ctx)->oom;
}

/* ONE walk of every declaration collects the Set elements and Dict keys; each
 * ask is then a scan of a short list (emit_native_program asks per struct, and
 * a walk per ask is O(structs x program)). Collected with no generic
 * substitution bound. @return 1 / 0 for the answer, -1 when the memo could not
 * be built (the caller falls back to the walk). */
static int
keyed_memo_has(const cg_t *cg, const velo_ast_node_t *sdecl, bool dict)
{
    cg_t *m = (cg_t *)cg; /* the memo is logically const */
    /* Collected unbound, so it must be asked unbound. */
    tsubst_assert_unbound();
    if (!m->memo_keyed_done) {
        struct keyed_collect c = {m, false};
        tsubst_saved_t saved = tsubst_bind(NULL, 0);
        for (size_t i = 0; i < cg->prog->items.count && !c.oom; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (d->kind == VELO_AST_TASK_DECL ||
                d->kind == VELO_AST_STRUCT_DECL ||
                d->kind == VELO_AST_ENUM_DECL) {
                (void)decl_has_feature_ctx(d, keyed_collect_node, &c);
            }
        }
        tsubst_restore(saved);
        if (c.oom) {
            m->memo_set_elems = NULL;
            m->memo_dict_keys = NULL;
            return -1;
        }
        m->memo_keyed_done = true;
    }
    for (const struct cg_sdecl_hit *h = dict ? m->memo_dict_keys
                                             : m->memo_set_elems;
         h != NULL; h = h->next) {
        if (h->sdecl == sdecl) {
            return 1;
        }
    }
    return 0;
}

/* @ref program_uses_struct_set_of_walk, memoized on @p cg. */
bool
program_uses_struct_set_of(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    int r = sdecl != NULL ? keyed_memo_has(cg, sdecl, false) : -1;
    return r < 0 ? program_uses_struct_set_of_walk(cg, sdecl) : r == 1;
}

/* @ref program_uses_struct_dict_of_walk, memoized on @p cg. */
bool
program_uses_struct_dict_of(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    int r = sdecl != NULL ? keyed_memo_has(cg, sdecl, true) : -1;
    return r < 0 ? program_uses_struct_dict_of_walk(cg, sdecl) : r == 1;
}

/* Emit the per-struct Dict[<S>, V] helpers — velo_cgdict_ii storage (struct
 * pointers in the int64 key slots, the key column a keyed body) keyed BY
 * VALUE through the shared probe (velo_cgkeyed_dict_*), the set helpers'
 * key-side twin and the same count rule: `__hash__` EXACTLY ONCE per find /
 * set / get / get_or on the query key; `__eq__` only against an entry with
 * an EQUAL cached hash, in insertion order, first match, as
 * `stored.__eq__(query)`; a miss appends with the cached hash. `static
 * inline`; an unused one is covered by the parity flags' demotion or a
 * unit's helper GC (codegen_gc.c). Emitted once
 * per struct used as a dict key, after emit_native_struct_keyed_ops. */
void
emit_native_struct_dict_helpers(cg_t *cg, const velo_ast_node_t *sdecl)
{
    char sn[CG_CNAME_BUF_MAX]; /* the struct's C name, `velo_user_<S>` */
    user_name_str(sn, sizeof sn, cg, cg->user_prefix, sdecl);
    const char *sfx = user_name_bare(cg, sn); /* the helper infix */
    char xtypes[160];
    char xparams[224];
    char xargs[96];
    pool_prefix_strings(cg, xtypes, sizeof xtypes, xparams, sizeof xparams,
                        xargs, sizeof xargs);
    cx_node_t *seq = cx_seq(cg);
    cx_push(
        cg, seq,
        cx_textf(
            cg,
            "static inline int64_t velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
            "find(velo_cgdict_ii "
            "*velo__d, struct %s *velo__k, velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err) {\n",
            sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgkeyed_dict_find(velo__d, "
                        "(int64_t)(uintptr_t)velo__k, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline void velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
                 "set(velo_arena_t "
                 "*velo__arena, %svelo_error_code_t *velo__err, "
                 "velo_cgdict_ii *velo__d, struct %s *velo__k, int64_t "
                 "velo__v) {\n",
                 sfx, xparams, sn));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgkeyed_dict_set(velo__arena, velo__d, "
                        "(int64_t)(uintptr_t)velo__k, velo__v, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(
        cg, seq,
        cx_textf(
            cg,
            "static inline int64_t velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
            "get(velo_cgdict_ii "
            "*velo__d, struct %s *velo__k, velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err) {\n",
            sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgkeyed_dict_get(velo__d, "
                        "(int64_t)(uintptr_t)velo__k, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline void velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
                 "del(velo_cgdict_ii "
                 "*velo__d, struct %s *velo__k, velo_arena_t "
                 "*velo__arena, %svelo_error_code_t *velo__err) {\n",
                 sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgkeyed_dict_del(velo__d, "
                        "(int64_t)(uintptr_t)velo__k, &velo__o, "
                        "velo__err);\n}\n"));
    cx_push(
        cg, seq,
        cx_textf(
            cg,
            "static inline int64_t velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
            "get_or("
            "velo_cgdict_ii *velo__d, struct %s *velo__k, int64_t "
            "velo__dflt, velo_arena_t *velo__arena, "
            "%svelo_error_code_t *velo__err) {\n",
            sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgkeyed_dict_get_or(velo__d, "
                        "(int64_t)(uintptr_t)velo__k, velo__dflt, &velo__o, "
                        "velo__err);\n}\n"));
    /* get_ptr: the value slot at the key, NULL on a miss (`d.get(k)` over
     * a by-value V: codegen_optional.c's `___I___from_ptr` wraps it). */
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline const int64_t "
                     "*velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL "get_ptr("
                     "velo_cgdict_ii *velo__d, struct %s *velo__k, "
                     "velo_arena_t *velo__arena, "
                     "%svelo_error_code_t *velo__err) {\n",
                     sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg,
                    "    int64_t velo__at = velo_cgkeyed_dict_find(velo__d, "
                    "(int64_t)(uintptr_t)velo__k, &velo__o, velo__err);\n"
                    "    return velo__at < 0 ? NULL : "
                    "&velo__d->velo__values[velo__at];\n}\n"));
    /* setdefault: a find, then on a miss (and no fault) the set, the VM's
     * DICT_SETDEFAULT probe for probe. */
    cx_push(
        cg, seq,
        cx_textf(
            cg,
            "static inline int64_t velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
            "setdefault("
            "velo_cgdict_ii *velo__d, struct %s *velo__k, int64_t "
            "velo__v, velo_arena_t *velo__arena, "
            "%svelo_error_code_t *velo__err) {\n",
            sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg,
                    "    int64_t velo__at = velo_cgkeyed_dict_find(velo__d, "
                    "(int64_t)(uintptr_t)velo__k, &velo__o, velo__err);\n"
                    "    if (velo__at >= 0) {\n"
                    "        return velo__d->velo__values[velo__at];\n"
                    "    }\n"
                    "    if (*velo__err == VELO_SUCCESS) {\n"
                    "        velo_cgkeyed_dict_set(velo__arena, velo__d, "
                    "(int64_t)(uintptr_t)velo__k, velo__v, &velo__o, "
                    "velo__err);\n"
                    "    }\n"
                    "    return velo__v;\n}\n"));
    /* pop(k[, default]): the value slot of the entry taken out, or the
     * default on a miss when there is one, else "key not found". */
    cx_push(
        cg, seq,
        cx_textf(
            cg,
            "static inline int64_t velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
            "pop("
            "velo_cgdict_ii *velo__d, struct %s *velo__k, int64_t "
            "velo__dflt, int velo__has_dflt, velo_arena_t *velo__arena, "
            "%svelo_error_code_t *velo__err) {\n",
            sfx, sn, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgkeyed_dict_pop(velo__d, "
                        "(int64_t)(uintptr_t)velo__k, velo__dflt, "
                        "velo__has_dflt, &velo__o, velo__err);\n}\n"));
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline velo_cgdict_ii "
                     "*velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL "new("
                     "velo_arena_t *velo__arena, %svelo_error_code_t "
                     "*velo__err, struct %s **velo__keys, const int64_t "
                     "*velo__vals, int64_t velo__n) {\n"
                     "    velo_cgdict_ii *velo__d = "
                     "velo_cgdict_ii_new(velo__arena, (const int64_t *)0, "
                     "(const int64_t *)0, 0);\n"
                     "    for (int64_t velo__i = 0; velo__i < velo__n; "
                     "velo__i++)\n"
                     "        velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL
                     "set(velo__arena, %svelo__err, "
                     "velo__d, velo__keys[velo__i], velo__vals[velo__i]);\n"
                     "    return velo__d;\n"
                     "}\n\n",
                     sfx, xparams, sn, sfx, xargs));
    /* The Dict merge (cgdict_bulk.h's velo_cgdict_ii_bulk) with this key's
     * ops; (arena, pools, err, ...) like new. */
    cx_push(
        cg, seq,
        cx_textf(cg,
                 "static inline velo_cgdict_ii "
                 "*velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL "bulk("
                 "velo_arena_t *velo__arena, %svelo_error_code_t "
                 "*velo__err, velo_cgkeyed_bulk_form velo__form, "
                 "velo_cgdict_ii *velo__d, const velo_cgdict_ii *velo__src, "
                 "const velo_list_i64 *velo__pairs, velo_cgdict_pair_fn "
                 "velo__pair) {\n",
                 sfx, xparams));
    cx_push(cg, seq, keyed_ops_open(cg, sfx, xargs));
    cx_push(cg, seq,
            cx_text(cg, "    return velo_cgdict_ii_bulk(velo__arena, "
                        "velo__form, velo__d, velo__src, velo__pairs, "
                        "velo__pair, &velo__o, velo__err);\n}\n\n"));
    cx_write(cg, seq);
}

/* ---- the @derive'd dunders: shells over velo/lang/cgstruct.h ----
 *
 * A struct's derived `__eq__` / `__hash__` / `__str__` (typecheck_derive.c
 * marks each synthesized method `derived`) is not lowered from its
 * synthesized body: the method is emitted as a SHELL -- the ordinary native
 * signature and prologue, then one call into the shared routine of
 * velo/lang/cgstruct.h over the struct's LAYOUT table, the same three
 * routines the VM calls (DEC-560-5 (a)). What stays per struct is DATA (the
 * kinds/offsets table, `velo_cgsl_<S>`) plus the trampolines cgstruct.h's
 * ops record needs for what only this backend can spell: a nested struct
 * field's own `__eq__` / `__str__` (hand-written or derived), an enum
 * field's string form, and an enum member's integer (a C `enum` of the
 * compiler's width, DEC-560-6 (a)). Only the trampolines a struct's derived
 * set and field kinds need are emitted. */

static const velo_ast_node_t *
struct_derived_dunder(const velo_ast_node_t *sdecl, const char *name,
                      uint32_t len)
{
    const velo_ast_node_t *m = method_of(sdecl, name, len);
    return m != NULL && m->derived ? m : NULL;
}

/* The RESOLVED static type of field @p f of @p sdecl (instantiation @p inst):
 * the FIELD node's recorded rtype -- what the VM's layout reads too (struct.c
 * field_kind) -- through the active substitution, else the annotation's. */
static const struct velo_lang_type *
derived_field_type(const velo_ast_node_t *sdecl,
                   const struct velo_lang_type *inst, const velo_ast_node_t *f)
{
    const struct velo_lang_type *t =
        f->rtype != NULL ? f->rtype : field_type(sdecl, inst, f);
    return tsubst_resolve(t);
}

/* The cgstruct.h kind of field @p f of @p sdecl (instantiation @p inst) --
 * its resolved type's kind, the same classification
 * velo_lang_slot_kind_of_type gives the VM's layout (an `@extern` handle
 * field is STRUCT here and a bare pointer member; the VM stamps it HANDLE
 * -- identity on both, cgstruct.h) -- into @p *k; false for a
 * kind the shared
 * routines do not carry (velo_cgstruct_kind_carried): such a struct keeps
 * its synthesized bodies (task_is_shared_derived). */
static bool
derived_field_kind(const velo_ast_node_t *sdecl,
                   const struct velo_lang_type *inst, const velo_ast_node_t *f,
                   velo_lang_type_kind_t *k)
{
    const struct velo_lang_type *t = derived_field_type(sdecl, inst, f);
    if (t == NULL || !velo_cgstruct_kind_carried(t->kind)) {
        return false;
    }
    *k = t->kind;
    return true;
}

/* Whether every field of @p sdecl is a kind the shared routines carry
 * (velo_cgstruct_kind_carried, the one copy): a generic instantiated at a
 * container field (`Box[List[int]]` with `@derive[eq]`) is not, and its
 * derived methods lower from their synthesized bodies as before, on both
 * backends (vm.c vm_struct_carried asks the same predicate of the layout). */
static bool
struct_derived_carried(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    const struct velo_lang_type *inst = struct_single_inst(cg, sdecl);
    for (size_t i = 0; i < sdecl->items.count; i++) {
        velo_lang_type_kind_t k;
        if (!derived_field_kind(sdecl, inst, sdecl->items.items[i], &k)) {
            return false;
        }
    }
    return true;
}

bool
task_is_shared_derived(const cg_t *cg, const velo_ast_node_t *task,
                       const velo_ast_node_t *owner)
{
    if (owner == NULL || owner->kind != VELO_AST_STRUCT_DECL ||
        decl_is_extern(owner) || !task->derived) {
        return false;
    }
    bool named =
        (task->text_len == 6 && memcmp(task->text, "__eq__", 6) == 0) ||
        (task->text_len == 8 && memcmp(task->text, "__hash__", 8) == 0) ||
        (task->text_len == 7 && memcmp(task->text, "__str__", 7) == 0);
    return named && !struct_is_multi(cg, owner) &&
           struct_derived_carried(cg, owner);
}

bool
struct_has_shared_derived(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    static const struct {
        const char *name;
        uint32_t len;
    } dunders[] = {{"__eq__", 6}, {"__hash__", 8}, {"__str__", 7}};
    for (size_t i = 0; i < sizeof dunders / sizeof dunders[0]; i++) {
        const velo_ast_node_t *m =
            struct_derived_dunder(sdecl, dunders[i].name, dunders[i].len);
        if (m != NULL && task_is_shared_derived(cg, m, sdecl)) {
            return true;
        }
    }
    return false;
}

/* The C spelling of a layout kind (the emitted table names the enumerator,
 * never its number: the VM's type.h is the one definition of the order). */
static const char *
kind_cname(velo_lang_type_kind_t k)
{
    switch (k) {
    case VELO_LT_INT:
        return "VELO_LT_INT";
    case VELO_LT_BOOL:
        return "VELO_LT_BOOL";
    case VELO_LT_CHAR:
        return "VELO_LT_CHAR";
    case VELO_LT_ENUM:
        return "VELO_LT_ENUM";
    case VELO_LT_FLOAT:
        return "VELO_LT_FLOAT";
    case VELO_LT_STRING:
        return "VELO_LT_STRING";
    case VELO_LT_BYTES:
        return "VELO_LT_BYTES";
    case VELO_LT_NONE:
        return "VELO_LT_NONE";
    case VELO_LT_STRUCT:
        return "VELO_LT_STRUCT";
    case VELO_LT_SUM:
        return "VELO_LT_SUM";
    case VELO_LT_PROTOCOL:
        return "VELO_LT_PROTOCOL";
    default:
        return "VELO_LT_ANY"; /* unreachable: derived_field_kind filtered */
    }
}

/* `<callee>(velo__x->velo__arena, <pools>, velo__x->velo__err, ` -- the
 * opening of a nested dunder call from inside a trampoline, over the ctx's
 * pool prefix (pool_prefix_ctx_strings' xctx spelling). */
static cx_node_t *
derived_tramp_call_open(cg_t *cg, cx_node_t *callee, const char *xctx)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, callee);
    cx_push(
        cg, seq,
        cx_textf(cg, "(velo__x->velo__arena, %svelo__x->velo__err, ", xctx));
    return seq;
}

/* The variant struct @p v (a SUM_DECL item) names, or NULL. */
static const velo_ast_node_t *
sum_variant_struct(const cg_t *cg, const velo_ast_node_t *v)
{
    return find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
}

/* Has every variant of @p sum an `__eq__` with a plain C symbol? */
static bool
sum_eq_variants_plain(const cg_t *cg, const velo_ast_node_t *sum)
{
    for (size_t i = 0; i < sum->items.count; i++) {
        const velo_ast_node_t *vs = sum_variant_struct(cg, sum->items.items[i]);
        const velo_ast_node_t *veq =
            vs != NULL ? method_of(vs, "__eq__", 6) : NULL;
        if (veq == NULL || struct_index(cg, vs) < 0 ||
            velo_ast_decl_is_generic(vs) || !task_emits_plain_fn(cg, veq)) {
            return false;
        }
    }
    return true;
}

bool
sum_eq_lowers(const cg_t *cg, const velo_ast_node_t *sum,
              const velo_ast_node_t *site)
{
    return sum_eq_variants_plain(cg, sum) ||
           CG_DECLINE(site, "a sum `==` whose variant `__eq__` has no plain "
                            "symbol");
}

void
sum_eq_cname(char *buf, size_t cap, cg_t *cg, const velo_ast_node_t *sum)
{
    char sn[CG_CNAME_BUF_MAX];
    user_name_str(sn, sizeof sn, cg, cg->user_prefix, sum);
    (void)snprintf(buf, cap, "velo_cgsumeq_%s", user_name_bare(cg, sn));
}

size_t
cg_pool_prefix_rows(const cg_t *cg, const char *ty[3], const char *nm[3])
{
    pool_row_t row[POOL_ROWS];
    pool_rows(cg, row);
    size_t n = 0;
    for (size_t i = 0; i < POOL_ROWS; i++) {
        if (row[i].on) {
            ty[n] = row[i].ty;
            nm[n] = row[i].nm;
            n++;
        }
    }
    return n;
}

void
sum_eq_prefix(cg_t *cg, cx_node_t *seq, bool params)
{
    if (native_uses_arena(cg)) {
        cx_push(cg, seq,
                cx_text(cg, params ? "velo_arena_t *velo__arena, "
                                   : "velo__arena, "));
    }
    pool_row_t row[POOL_ROWS];
    pool_rows(cg, row);
    for (size_t i = 0; i < POOL_ROWS; i++) {
        if (row[i].on) {
            cx_push(cg, seq,
                    cx_textf(cg, "%s%s, ", params ? row[i].ty : "", row[i].nm));
        }
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq,
                cx_text(cg, params ? "velo_error_code_t *velo__err, "
                                   : "velo__err, "));
    }
}

void
emit_native_sum_eq(cg_t *cg, const velo_ast_node_t *sum)
{
    if (velo_ast_sum_eq_form(sum) != VELO_AST_SUM_EQ_STRUCTURAL ||
        !sum_eq_variants_plain(cg, sum)) {
        return; /* no structural `==` of it lowers natively */
    }
    char fn[CG_CNAME_BUF_MAX + 16];
    sum_eq_cname(fn, sizeof fn, cg, sum);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg,
                     "/* `==` on the sum %.*s: None equals only None, two "
                     "variants are unequal,\n * one variant compares by its "
                     "`__eq__`. */\nstatic inline bool\n%s(",
                     (int)sum->text_len, sum->text, fn));
    sum_eq_prefix(cg, seq, true);
    cx_push(cg, seq,
            cx_text(cg, "velo_cgproto velo__a, velo_cgproto velo__b)\n{\n"
                        "    if (velo__a.velo__obj == NULL || "
                        "velo__b.velo__obj == NULL) {\n"
                        "        return velo__a.velo__obj == "
                        "velo__b.velo__obj;\n"
                        "    }\n"
                        "    if (velo__a.velo__tag != velo__b.velo__tag) {\n"
                        "        return false;\n"
                        "    }\n"
                        "    switch (velo__a.velo__tag) {\n"));
    for (size_t i = 0; i < sum->items.count; i++) {
        const velo_ast_node_t *vs = sum_variant_struct(cg, sum->items.items[i]);
        const velo_ast_node_t *veq = method_of(vs, "__eq__", 6);
        cx_push(cg, seq,
                cx_textf(cg, "    case %d:\n        return ",
                         (int)struct_index(cg, vs)));
        cx_push(cg, seq,
                cx_member_cname(cg, cg->user_prefix, vs->mod_id, vs, veq->text,
                                veq->text_len));
        cx_push(cg, seq, cx_text(cg, "("));
        sum_eq_prefix(cg, seq, false);
        cx_push(cg, seq, cx_text(cg, "(struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, vs->mod_id, vs, NULL,
                             NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *)velo__a.velo__obj, "));
        if (eq_other_is_cgproto(cg, vs)) {
            cx_push(cg, seq, cx_text(cg, "velo__b);\n"));
        } else {
            cx_push(cg, seq, cx_text(cg, "(struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, vs->mod_id, vs, NULL,
                                 NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *)velo__b.velo__obj);\n"));
        }
    }
    cx_push(cg, seq,
            cx_text(cg, "    default:\n        return false;\n    }\n}\n\n"));
    cx_write(cg, seq);
}

/* The `eq` trampoline's case @p i for sum field @p f, whose two cells
 * cgstruct.h hands over: the sum's velo_cgsumeq_<X> when its `==` is
 * structural; an identity sum takes the default arm (the cells differ, so
 * unequal). false = latched. */
static bool
derived_eq_sum_case(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *sdecl,
                    const struct velo_lang_type *inst, const velo_ast_node_t *f,
                    size_t i, const char *xctx)
{
    const velo_ast_node_t *sum =
        sum_decl_of_type(derived_field_type(sdecl, inst, f));
    if (sum == NULL ||
        velo_ast_sum_eq_form(sum) != VELO_AST_SUM_EQ_STRUCTURAL) {
        return true;
    }
    if (!sum_eq_variants_plain(cg, sum)) {
        cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                "a derived __eq__'s sum field has a variant __eq__ with no "
                "plain symbol");
        return false;
    }
    char fn[CG_CNAME_BUF_MAX + 16];
    sum_eq_cname(fn, sizeof fn, cg, sum);
    cx_push(cg, seq, cx_textf(cg, "    case %zu: *velo__out = %s(", i, fn));
    if (native_uses_arena(cg)) {
        cx_push(cg, seq, cx_text(cg, "velo__x->velo__arena, "));
    }
    cx_push(cg, seq, cx_text(cg, xctx));
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, "velo__x->velo__err, "));
    }
    cx_push(cg, seq,
            cx_text(cg, "*(const velo_cgproto *)velo__a, *(const velo_cgproto "
                        "*)velo__b); break;\n"));
    return true;
}

/* The `str` trampoline's case @p i for sum field @p f: a switch on the
 * cell's tag (struct_index, rd_sum's key) calling the held variant's
 * `__str__`, or its opaque `#Name`. A variant whose `__str__` has no plain
 * symbol never reaches here: the gate declined the synthesized body's
 * `str(self.f)` (render_type_ok). false = latched. */
static bool
derived_str_sum_case(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst,
                     const velo_ast_node_t *f, size_t i, const char *xctx)
{
    const velo_ast_node_t *sumdecl =
        sum_decl_of_type(derived_field_type(sdecl, inst, f));
    if (sumdecl == NULL) {
        cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                "a derived __str__'s sum field could not be named");
        return false;
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "    case %zu: {\n"
                     "        const velo_cgproto velo__cell = velo__s->",
                     i));
    cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
    cx_push(cg, seq,
            cx_text(cg, ";\n        switch (velo__cell.velo__tag) {\n"));
    for (size_t v = 0; v < sumdecl->items.count; v++) {
        const velo_ast_node_t *vn = sumdecl->items.items[v];
        const velo_ast_node_t *vs =
            find_struct_by_name(cg, vn->mod_id, vn->text, vn->text_len);
        int32_t tag = vs != NULL ? struct_index(cg, vs) : -1;
        if (tag < 0 || struct_parking_str(cg, vs) != NULL) {
            cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                    "a derived __str__'s sum variant could not be rendered");
            return false;
        }
        const velo_ast_node_t *vstr = method_of(vs, "__str__", 7);
        cx_push(cg, seq, cx_textf(cg, "        case %d: velo__r = ", (int)tag));
        if (vstr != NULL) {
            cx_push(cg, seq,
                    derived_tramp_call_open(
                        cg,
                        cx_member_cname(cg, cg->user_prefix, vs->mod_id, vs,
                                        vstr->text, vstr->text_len),
                        xctx));
            cx_push(cg, seq, cx_text(cg, "(struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, vs->mod_id, vs, NULL,
                                 NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *)velo__cell.velo__obj); break;\n"));
        } else {
            uint32_t vnlen = 6;
            const char *nm = velo_ast_struct_shown_name(vs, &vnlen);
            cx_push(cg, seq,
                    cx_textf(cg,
                             "velo_cgstr_lit(velo__x->velo__arena, "
                             "\"#%.*s\", %d); break;\n",
                             (int)vnlen, nm, (int)vnlen + 1));
        }
    }
    cx_push(cg, seq,
            cx_text(cg, "        default: break;\n        }\n        break;\n"
                        "    }\n"));
    return true;
}

/* Which of the three trampolines @p sdecl needs -- the one copy of the rule,
 * read by the emitter (which writes exactly those) and by the shell (whose
 * ops record names exactly those, NULL for the rest). A field kind the
 * routines do not carry counts as nothing here; the emitter declines it. */
static void
derived_ops_wants(const cg_t *cg, const velo_ast_node_t *sdecl, bool *i64,
                  bool *eq, bool *str)
{
    const struct velo_lang_type *inst = struct_single_inst(cg, sdecl);
    const velo_ast_node_t *d_eq = struct_derived_dunder(sdecl, "__eq__", 6);
    const velo_ast_node_t *d_hash = struct_derived_dunder(sdecl, "__hash__", 8);
    const velo_ast_node_t *d_str = struct_derived_dunder(sdecl, "__str__", 7);
    bool any_enum = false;
    bool any_struct_eq = false;
    bool any_str_field = false;
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        velo_lang_type_kind_t k = VELO_LT_ANY;
        (void)derived_field_kind(sdecl, inst, f, &k);
        if (k == VELO_LT_ENUM) {
            any_enum = true;
            any_str_field = true;
        } else if (k == VELO_LT_SUM) {
            any_str_field = true;
            const struct velo_lang_type *ft =
                derived_field_type(sdecl, inst, f);
            if (ft != NULL && ft->sdecl != NULL &&
                velo_ast_sum_eq_form(ft->sdecl) == VELO_AST_SUM_EQ_STRUCTURAL) {
                any_struct_eq = true;
            }
        } else if (k == VELO_LT_STRUCT) {
            any_str_field = true;
            const struct velo_lang_type *ft =
                derived_field_type(sdecl, inst, f);
            if (ft != NULL && method_of(ft->sdecl, "__eq__", 6) != NULL) {
                any_struct_eq = true;
            }
        }
    }
    *i64 = any_enum && (d_eq != NULL || d_hash != NULL || d_str != NULL);
    *eq = d_eq != NULL && any_struct_eq;
    *str = d_str != NULL && any_str_field;
}

void
emit_native_struct_derived_ops(cg_t *cg, const velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *d_eq = struct_derived_dunder(sdecl, "__eq__", 6);
    const velo_ast_node_t *d_hash = struct_derived_dunder(sdecl, "__hash__", 8);
    const velo_ast_node_t *d_str = struct_derived_dunder(sdecl, "__str__", 7);
    if (d_eq == NULL && d_hash == NULL && d_str == NULL) {
        return;
    }
    /* A multiply-instantiated generic ORIGINAL (the front end clones a
     * generic with methods per instantiation, so none reaches here with a
     * derived method) or a struct with a field kind the routines do not
     * carry: no table, and its methods lower from their synthesized bodies
     * (the same task_is_shared_derived answer the method emitter reads). */
    if (struct_is_multi(cg, sdecl) || !struct_derived_carried(cg, sdecl)) {
        return;
    }
    const struct velo_lang_type *inst = struct_single_inst(cg, sdecl);
    const uint16_t mod = sdecl->mod_id;
    char sn[CG_CNAME_BUF_MAX];
    user_name_str(sn, sizeof sn, cg, cg->user_prefix, sdecl);
    const char *sfx = user_name_bare(cg, sn);
    char xtypes[160];
    char xparams[224];
    char xargs[96];
    pool_prefix_strings(cg, xtypes, sizeof xtypes, xparams, sizeof xparams,
                        xargs, sizeof xargs);
    char xfields[224];
    char xctx[160];
    pool_prefix_ctx_strings(cg, xfields, sizeof xfields, xctx, sizeof xctx);

    const size_t nf = sdecl->items.count;
    bool any_cell = false;
    for (size_t i = 0; i < nf; i++) {
        velo_lang_type_kind_t k = VELO_LT_ANY;
        (void)derived_field_kind(sdecl, inst, sdecl->items.items[i], &k);
        any_cell = any_cell || k == VELO_LT_SUM || k == VELO_LT_PROTOCOL;
    }
    bool want_i64 = false;
    bool want_eq = false;
    bool want_str = false;
    derived_ops_wants(cg, sdecl, &want_i64, &want_eq, &want_str);

    uint32_t base_len = 0;
    const char *base = velo_ast_decl_base_name(sdecl, &base_len);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg,
                     "/* %s: its @derive'd dunders are velo/lang/cgstruct.h's "
                     "shared routines over this\n * layout; the "
                     "velo_cgsops_%s_* trampolines are what only this\n * "
                     "backend can spell (a field's own dunder, an enum "
                     "member's integer). */\n",
                     sfx, sfx));
    if (any_cell) {
        /* cgstruct.h reads a cell's object word at +8; the VM asserts its
         * side (vm.c), the emitted C its own, once per table that has one. */
        cx_push(cg, seq,
                cx_text(cg, "_Static_assert(offsetof(velo_cgproto, velo__obj) "
                            "== 8, \"a velo_cgproto's object is its second "
                            "word (velo/lang/cgstruct.h)\");\n"));
    }
    if (nf > 0) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "static const velo_lang_type_kind_t "
                         "velo_cgsl_%s" VELO_MANGLE_JOINT_INTERNAL
                         "kinds[%zu] = {",
                         sfx, nf));
        for (size_t i = 0; i < nf; i++) {
            velo_lang_type_kind_t k = VELO_LT_ANY;
            (void)derived_field_kind(sdecl, inst, sdecl->items.items[i], &k);
            cx_push(cg, seq,
                    cx_textf(cg, "%s%s", i > 0 ? ", " : "", kind_cname(k)));
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         "};\nstatic const uint32_t "
                         "velo_cgsl_%s" VELO_MANGLE_JOINT_INTERNAL
                         "offsets[%zu] "
                         "= {",
                         sfx, nf));
        for (size_t i = 0; i < nf; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            cx_push(cg, seq,
                    cx_textf(cg, "%soffsetof(struct ", i > 0 ? ", " : ""));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL,
                                 inst, 0, NULL));
            cx_push(cg, seq, cx_text(cg, ", "));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "static const velo_cgstruct_layout velo_cgsl_%s = "
                     "{\"%.*s\", %u, %zu, ",
                     sfx, (int)base_len, base, base_len, nf));
    if (nf > 0) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgsl_%s" VELO_MANGLE_JOINT_INTERNAL
                         "kinds, velo_cgsl_%s" VELO_MANGLE_JOINT_INTERNAL
                         "offsets};\n",
                         sfx, sfx));
    } else {
        cx_push(cg, seq,
                cx_text(cg, "(const velo_lang_type_kind_t *)0, "
                            "(const uint32_t *)0};\n"));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "typedef struct velo_cgsops_%s_ctx {\n"
                     "    velo_arena_t *velo__arena;\n"
                     "    %svelo_error_code_t *velo__err;\n"
                     "} velo_cgsops_%s_ctx;\n",
                     sfx, xfields, sfx));

    if (want_i64) {
        /* An enum member's integer: `(int64_t)self->f`, the cast every
         * emitted `int(e)` / `hash(e)` / `==` on an enum member makes --
         * exact for whatever width and signedness the C compiler gave the
         * `enum`. */
        cx_push(cg, seq,
                cx_textf(cg,
                         "static int64_t velo_cgsops_%s_i64(void *velo__c, "
                         "const velo_cgstruct_layout *velo__l, uint32_t "
                         "velo__i, const void *velo__o) {\n"
                         "    const struct %s *velo__s = (const struct %s "
                         "*)velo__o;\n"
                         "    (void)velo__c; (void)velo__l;\n"
                         "    switch (velo__i) {\n",
                         sfx, sn, sn));
        for (size_t i = 0; i < nf; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            velo_lang_type_kind_t k = VELO_LT_ANY;
            (void)derived_field_kind(sdecl, inst, f, &k);
            if (k != VELO_LT_ENUM) {
                continue;
            }
            cx_push(cg, seq,
                    cx_textf(cg, "    case %zu: return (int64_t)velo__s->", i));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        cx_push(cg, seq, cx_text(cg, "    default: return 0;\n    }\n}\n"));
    }
    if (want_eq) {
        /* A struct field's own equality: the field type's `__eq__` (hand-
         * written or derived -- a derived one is itself a shell over these
         * routines) when it declares one, else identity -- the rule the
         * checker's `==` dispatch applies (typecheck_expr.c). Both operands
         * are present: cgstruct.h did the None-safety. */
        cx_push(
            cg, seq,
            cx_textf(cg,
                     "static bool velo_cgsops_%s_eq(void *velo__c, const "
                     "velo_cgstruct_layout *velo__l, uint32_t velo__i, "
                     "const void *velo__a, const void *velo__b, bool "
                     "*velo__out) {\n"
                     "    velo_cgsops_%s_ctx *velo__x = (velo_cgsops_%s_ctx "
                     "*)velo__c;\n"
                     "    (void)velo__l;\n"
                     "    switch (velo__i) {\n",
                     sfx, sfx, sfx));
        for (size_t i = 0; i < nf; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            velo_lang_type_kind_t k = VELO_LT_ANY;
            (void)derived_field_kind(sdecl, inst, f, &k);
            if (k == VELO_LT_SUM) {
                if (!derived_eq_sum_case(cg, seq, sdecl, inst, f, i, xctx)) {
                    return;
                }
                continue;
            }
            if (k != VELO_LT_STRUCT) {
                continue;
            }
            const struct velo_lang_type *ft =
                derived_field_type(sdecl, inst, f);
            const velo_ast_node_t *fs = ft != NULL ? ft->sdecl : NULL;
            const velo_ast_node_t *feq =
                fs != NULL ? method_of(fs, "__eq__", 6) : NULL;
            if (feq == NULL) {
                continue; /* identity: the default arm */
            }
            cx_push(cg, seq, cx_textf(cg, "    case %zu: *velo__out = ", i));
            cx_push(cg, seq,
                    derived_tramp_call_open(
                        cg,
                        cx_member_cname(cg, cg->user_prefix, fs->mod_id, fs,
                                        feq->text, feq->text_len),
                        xctx));
            cx_push(cg, seq, cx_text(cg, "(struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, fs->mod_id, fs, NULL,
                                 ft, 0, NULL));
            if (eq_other_is_cgproto(cg, fs)) {
                /* the field's `__eq__` takes a protocol / sum
                 * `other`: pass the minted cell, as the keyed trampoline. */
                cx_push(cg, seq, cx_text(cg, " *)(uintptr_t)velo__a, "));
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "(velo_cgproto){%d, (void *)(uintptr_t)"
                                 "velo__b}); break;\n",
                                 (int)struct_index(cg, fs)));
                continue;
            }
            cx_push(cg, seq, cx_text(cg, " *)(uintptr_t)velo__a, (struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, fs->mod_id, fs, NULL,
                                 ft, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *)(uintptr_t)velo__b); break;\n"));
        }
        /* An identity-sum field reaches the default only after cgstruct.h
         * found its two objects distinct, so its answer is unequal. */
        cx_push(cg, seq,
                cx_text(cg, "    default: *velo__out = velo__a == velo__b; "
                            "break;\n"
                            "    }\n"
                            "    return *velo__x->velo__err == VELO_SUCCESS;\n"
                            "}\n"));
    }
    if (want_str) {
        /* A struct field's string form (`__str__`, else the opaque `#Name`),
         * a sum field's (its held variant's, by the cell's tag) or an enum
         * field's (its string form, else its integer): the same spellings
         * lower_native_expr gives `str(self.f)` for each. The field is
         * present (cgstruct.h rendered a None itself). */
        cx_push(
            cg, seq,
            cx_textf(cg,
                     "static bool velo_cgsops_%s_str(void *velo__c, const "
                     "velo_cgstruct_layout *velo__l, uint32_t velo__i, "
                     "const void *velo__o, velo_cgstruct_sb *velo__sb) {\n"
                     "    velo_cgsops_%s_ctx *velo__x = (velo_cgsops_%s_ctx "
                     "*)velo__c;\n"
                     "    const struct %s *velo__s = (const struct %s "
                     "*)velo__o;\n"
                     "    velo_cgstr *velo__r = &velo_cg_oom_str;\n"
                     "    (void)velo__l; (void)velo__s;\n"
                     "    switch (velo__i) {\n",
                     sfx, sfx, sfx, sn, sn));
        for (size_t i = 0; i < nf; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            velo_lang_type_kind_t k = VELO_LT_ANY;
            (void)derived_field_kind(sdecl, inst, f, &k);
            if (k == VELO_LT_STRUCT) {
                const struct velo_lang_type *ft =
                    derived_field_type(sdecl, inst, f);
                const velo_ast_node_t *fs = ft != NULL ? ft->sdecl : NULL;
                const velo_ast_node_t *fstr =
                    fs != NULL ? method_of(fs, "__str__", 7) : NULL;
                cx_push(cg, seq, cx_textf(cg, "    case %zu: velo__r = ", i));
                if (fstr != NULL) {
                    cx_push(cg, seq,
                            derived_tramp_call_open(
                                cg,
                                cx_member_cname(cg, cg->user_prefix, fs->mod_id,
                                                fs, fstr->text, fstr->text_len),
                                xctx));
                    cx_push(cg, seq, cx_text(cg, "velo__s->"));
                    cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
                    cx_push(cg, seq, cx_text(cg, "); break;\n"));
                } else {
                    uint32_t fnlen = 6;
                    const char *nm =
                        fs != NULL ? velo_ast_struct_shown_name(fs, &fnlen)
                                   : "struct";
                    int nlen = (int)fnlen;
                    cx_push(cg, seq,
                            cx_textf(cg,
                                     "velo_cgstr_lit(velo__x->velo__arena, "
                                     "\"#%.*s\", %d); break;\n",
                                     nlen, nm, nlen + 1));
                }
            } else if (k == VELO_LT_SUM) {
                if (!derived_str_sum_case(cg, seq, sdecl, inst, f, i, xctx)) {
                    return;
                }
            } else if (k == VELO_LT_ENUM) {
                const struct velo_lang_type *ft =
                    derived_field_type(sdecl, inst, f);
                const velo_ast_node_t *edecl = ft != NULL ? ft->sdecl : NULL;
                cx_node_t *callee =
                    edecl != NULL ? enum_str_callee(cg, edecl) : NULL;
                if (cg->failed) {
                    return; /* enum_str_callee declined (a missing form) */
                }
                cx_push(cg, seq, cx_textf(cg, "    case %zu: velo__r = ", i));
                if (callee != NULL) {
                    cx_push(cg, seq, derived_tramp_call_open(cg, callee, xctx));
                    cx_push(cg, seq, cx_text(cg, "velo__s->"));
                    cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
                    cx_push(cg, seq, cx_text(cg, "); break;\n"));
                } else {
                    /* No enum declaration known: the integer. */
                    cx_push(cg, seq,
                            cx_text(cg, "velo_cgstr_from_i64(velo__x->"
                                        "velo__arena, (int64_t)velo__s->"));
                    cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
                    cx_push(cg, seq, cx_text(cg, "); break;\n"));
                }
            }
        }
        cx_push(cg, seq,
                cx_text(cg, "    default: break;\n"
                            "    }\n"
                            "    velo_cgstruct_sb_put(velo__sb, "
                            "velo__r->velo__bytes, "
                            "(size_t)velo__r->velo__len);\n"
                            "    return *velo__x->velo__err == VELO_SUCCESS;\n"
                            "}\n"));
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_write(cg, seq);
}

cx_node_t *
lower_shared_derived_body(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                          const velo_ast_node_t *owner)
{
    cx_node_t *seq = cx_seq(cg);
    if (!native_uses_arena(cg) || !cg->native_has_fallible) {
        /* Unreachable: a program with a struct threads the arena, and a
         * synthesized body's field reads make it fallible (codegen_feature.c
         * node_has_fallible) -- the shell reads both. Say so, never emit a
         * shell that names an undeclared parameter. */
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "a derived dunder's shell needs the arena and the fault latch");
        return seq;
    }
    char sn[CG_CNAME_BUF_MAX];
    user_name_str(sn, sizeof sn, cg, cg->user_prefix, owner);
    const char *sfx = user_name_bare(cg, sn);
    char xtypes[160];
    char xparams[224];
    char xargs[96];
    pool_prefix_strings(cg, xtypes, sizeof xtypes, xparams, sizeof xparams,
                        xargs, sizeof xargs);
    bool w_i64 = false;
    bool w_eq = false;
    bool w_str = false;
    derived_ops_wants(cg, owner, &w_i64, &w_eq, &w_str);
    /* `velo_cgsops_<S>_<op>` over a bare name user_name_fits bounds. */
    char eqfn[CG_CNAME_BUF_MAX + 16];
    char i64fn[CG_CNAME_BUF_MAX + 16];
    char strfn[CG_CNAME_BUF_MAX + 16];
    snprintf(eqfn, sizeof eqfn, w_eq ? "velo_cgsops_%s_eq" : "(void *)0", sfx);
    snprintf(i64fn, sizeof i64fn, w_i64 ? "velo_cgsops_%s_i64" : "(void *)0",
             sfx);
    snprintf(strfn, sizeof strfn, w_str ? "velo_cgsops_%s_str" : "(void *)0",
             sfx);
    /* The synthesized `return <expr>` is the one statement of the body and
     * carries the struct's position: its fault site is the shell's, exactly
     * as lowering it would have stamped (lower_native_stmt, T2b). */
    const velo_ast_node_t *ret = task->b != NULL && task->b->items.count == 1
                                     ? task->b->items.items[0]
                                     : NULL;
    if (ret == NULL || ret->kind != VELO_AST_RETURN || ret->a == NULL) {
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "a derived dunder's body is not the one synthesized return");
        return seq;
    }
    const int saved_site = cg->cur_fault_site;
    const velo_ast_node_t *saved_site_node = cg->cur_fault_node;
    cg->cur_fault_site = cg_fault_site_index(cg, mod, ret);
    cg->cur_fault_node = ret;
    const bool is_eq = task->text_len == 6;
    const bool is_hash = task->text_len == 8;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    if (is_eq && owner->items.count > 0) {
        /* `other` None: the synthesized body's first `other.f` read faults
         * NONE_FIELD_GET (a zero-field struct reads nothing and is simply
         * equal) -- the same latch and site, before the routine runs. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (other == NULL) {\n"));
        cg->indent++;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_cgfault_kind(velo__err, "
                            "VELO_LANG_FAULT_NONE_FIELD_GET);"));
        if (cg->cur_fault_site > 0) {
            cx_push(cg, seq,
                    cx_textf(cg, " velo_cgsite(%d);", cg->cur_fault_site));
        }
        cx_push(cg, seq, cx_text(cg, "\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, lower_native_error_bail(cg, mod));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_cgsops_%s_ctx velo__sc = {velo__arena, "
                     "%svelo__err};\n",
                     sfx, xargs));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_cgstruct_ops velo__so = {&velo__sc, %s, %s, %s};\n",
                     eqfn, i64fn, strfn));
    cx_push(cg, seq, cx_indent(cg));
    if (is_eq) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "bool velo__rret = velo_cgstruct_derived_eq(&velo_"
                         "cgsl_%s, self, other, &velo__so);\n",
                         sfx));
    } else if (is_hash) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "int64_t velo__rret = velo_cgstruct_derived_hash(&"
                         "velo_cgsl_%s, self, &velo__so);\n",
                         sfx));
    } else {
        /* The text is built in the arena (velo_cgstruct_sb_grow_arena, whose
         * OOM arm is velo_cgalloc's) and wrapped without a copy. */
        cx_push(cg, seq, cx_text(cg, "velo_cgstruct_sb velo__sb;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_cgstruct_sb_init(&velo__sb, "
                            "velo_cgstruct_sb_grow_arena, velo__arena);\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "(void)velo_cgstruct_derived_str(&velo_cgsl_%s, self, "
                         "&velo__so, &velo__sb);\n",
                         sfx));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_cgstr *velo__rret = velo__sb.velo__oom ? "
                            "&velo_cg_oom_str : velo_cgstr_wrap(velo__arena, "
                            "velo__sb.velo__buf, (int64_t)velo__sb.velo__len);"
                            "\n"));
    }
    /* No site of the body's own after the routine: a field dunder's fault
     * keeps its own position, and a position-less one (an entry's depth
     * check, an OOM) names the statement that rendered, hashed or compared,
     * as the VM's shared routine does. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "return velo__rret;\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->cur_fault_site = saved_site;
    cg->cur_fault_node = saved_site_node;
    return seq;
}
